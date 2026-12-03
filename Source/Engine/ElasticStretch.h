#pragma once
#include "third_party/signalsmith/signalsmith-stretch.h"
#include "ResamplingKernel.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace studio::stretch
{
// A finite, random-access input and sequential output. Frame coordinates are at
// the same rate on each side. Map(0) is zero, Map(outputFrames) is inputFrames.
// Outside the source window we feed silence, including the latency compensation.
namespace detail
{
template <class Map, class Read, class Write, class Cancel>
std::string renderMapped(double rate, int channels, std::int64_t inputFrames, std::int64_t outputFrames,
                         Map&& sourceFrameAtOutput, Read&& read, Write&& write, Cancel&& cancel,
                         const std::vector<std::int64_t>& outputBoundaries = {})
{
    using Frame = std::int64_t;
    signalsmith::stretch::SignalsmithStretch<float> dsp(20261118);
    dsp.presetDefault(channels, float(rate));
    dsp.setTransposeSemitones(0.f);
    const int lookahead = dsp.inputLatency(), delay = dsp.outputLatency();
    const int inputCapacity = std::max(16384, lookahead), outputCapacity = std::max(256, delay);
    std::array<std::vector<float>, 2> input, output;
    std::array<float*, 2> in{}, out{};
    for (int ch = 0; ch < channels; ++ch)
    {
        input[ch].resize(size_t(inputCapacity));
        output[ch].resize(size_t(outputCapacity));
        in[ch] = input[ch].data();
        out[ch] = output[ch].data();
    }
    auto fetch = [&](Frame frame, int n)
    {
        const int valid = int(std::clamp<Frame>(inputFrames - frame, 0, n));
        if (valid && !read(frame, valid, in.data()))
            return false;
        for (int ch = 0; ch < channels; ++ch)
            std::fill_n(in[ch] + valid, n - valid, 0.f);
        return true;
    };
    auto mapped = [&](Frame f) -> Frame
    {
        if (f == outputFrames)
            return inputFrames;
        const double value = sourceFrameAtOutput(double(f));
        if (!std::isfinite(value))
            return -1;
        // Round at absolute boundaries only; no accumulated ratio rounding.
        return std::llround(std::clamp(value, 0., double(inputFrames)));
    };
    if (cancel())
        return "Elastic preparation canceled.";
    if (!fetch(0, lookahead))
        return "Could not read elastic source.";
    const int head = int(std::min<Frame>(256, outputFrames));
    dsp.seek(in, lookahead, std::max(.000001, double(mapped(head)) / head));
    auto emit = [&](Frame generated, int n)
    {
        const int skip = int(std::clamp<Frame>(delay - generated, 0, n));
        const int kept = int(std::clamp<Frame>(outputFrames + delay - generated - skip, 0, n - skip));
        if (!kept)
            return true;
        std::array<const float*, 2> data{out[0] + skip, channels > 1 ? out[1] + skip : nullptr};
        return write(data.data(), kept);
    };
    Frame inAt = 0, outAt = 0;
    double finalSlope = 1.;
    size_t edge = 0;
    while (outAt < outputFrames)
    {
        if (cancel())
            return "Elastic preparation canceled.";
        while (edge < outputBoundaries.size() && outputBoundaries[edge] <= outAt)
            ++edge;
        const Frame boundary =
            edge < outputBoundaries.size() ? std::min(outputFrames, outputBoundaries[edge]) : outputFrames;
        int n = int(std::min<Frame>(256, boundary - outAt));
        auto next = mapped(outAt + n);
        while (next - inAt > inputCapacity && n > 1)
        {
            n = (n + 1) / 2;
            next = mapped(outAt + n);
        }
        if (next < inAt || next - inAt > inputCapacity)
            return "Elastic marker spacing exceeds the supported processing range.";
        const int consume = int(next - inAt);
        if (!fetch(inAt + lookahead, consume))
            return "Could not read elastic source.";
        dsp.process(in, consume, out, n);
        if (!emit(outAt, n))
            return "Could not write the prepared elastic audio.";
        finalSlope = double(consume) / n;
        inAt = next;
        outAt += n;
    }
    if (cancel())
        return "Elastic preparation canceled.";
    dsp.flush(out, delay, float(finalSlope));
    return emit(outputFrames, delay) ? std::string{} : "Could not write the end of the prepared elastic audio.";
}

} // namespace detail

// A band-limited sample-rate transform fixes pitch independently of the
// spectral peak-bin estimates. The stretcher then places this virtual source
// on the original target timeline, including its exact anchor boundaries.
template <class Map, class Read, class Write, class Cancel>
std::string render(double rate, int channels, std::int64_t inputFrames, std::int64_t outputFrames,
                   double semitones, Map&& sourceFrameAtOutput, Read&& read, Write&& write, Cancel&& cancel,
                   const std::vector<std::int64_t>& outputBoundaries = {})
{
    using Frame = std::int64_t;
    if (!(rate >= 4000. && rate <= 768000.) || channels < 1 || channels > 2 || inputFrames < 1 ||
        outputFrames < 1 || !std::isfinite(semitones) || std::abs(semitones) > 24.)
        return "Invalid elastic audio dimensions or transpose.";
    // Frame offsets must remain exactly representable after the largest pitch ratio.
    constexpr Frame precisionLimit = Frame(1) << 50;
    if (inputFrames > precisionLimit || outputFrames > precisionLimit)
        return "Elastic source or timeline exceeds frame-address precision.";
    if (semitones == 0.)
        return detail::renderMapped(rate, channels, inputFrames, outputFrames, sourceFrameAtOutput, read, write,
                                    cancel, outputBoundaries);
    const double pitch = std::exp2(semitones / 12.);
    const Frame shiftedLength = std::max<Frame>(1, std::llround(inputFrames / pitch));
    ResamplingKernel kernel(rate, rate / pitch);
    const int left = kernel.length() / 2 - 1, right = kernel.length() / 2;
    std::array<std::vector<float>, 2> source;
    auto resampled = [&](Frame first, int count, float* const* dest)
    {
        const Frame begin = std::max<Frame>(0, Frame(std::floor(first * pitch)) - left);
        const Frame end = std::min(inputFrames, Frame(std::floor((first + count - 1) * pitch)) + right + 1);
        const int n = int(std::max<Frame>(0, end - begin));
        std::array<float*, 2> ptrs{};
        for (int ch = 0; ch < channels; ++ch)
        {
            source[ch].resize(size_t(n));
            ptrs[ch] = source[ch].data();
        }
        if (n && !read(begin, n, ptrs.data()))
            return false;
        for (int i = 0; i < count; ++i)
        {
            const double point = (first + i) * pitch;
            const auto whole = Frame(std::floor(point));
            for (int ch = 0; ch < channels; ++ch)
                dest[ch][i] = kernel.read(ptrs[ch], n, int(whole - begin) - left, point - whole);
        }
        return true;
    };
    auto shifted = [&](double f) { return sourceFrameAtOutput(f) / pitch; };
    return detail::renderMapped(rate, channels, shiftedLength, outputFrames, shifted, resampled, write, cancel,
                                outputBoundaries);
}
} // namespace studio::stretch
