#pragma once

#include <algorithm>
#include <cmath>

namespace studio::vectorFilter
{
struct Drive
{
    explicit Drive(float excessGain = 0.f) noexcept
    {
        const auto strength = 2.75f * excessGain;
        curvature = strength * strength;
        compensation = std::min(1.70f, std::sqrt(1.f + .0169f * curvature));
    }

    bool active() const noexcept { return curvature > 0.f; }

    float oversampled(float input) const noexcept
    {
        return input + blend * input * (compensation / slopeDenominator(input) - 1.f);
    }

    float antialiased(float input, float previous) const noexcept
    {
        // Divide the antiderivative difference using its rationalized form. Averaging
        // the nonlinear residue alone avoids the half-sample delay on the clean signal.
        const auto denominator = slopeDenominator(input) + slopeDenominator(previous);
        return input + blend * (input + previous) * (compensation / denominator - .5f);
    }

private:
    float slopeDenominator(float input) const noexcept
    {
        return std::sqrt(1.f + curvature * input * input);
    }

    static constexpr float blend = .78f;
    float curvature = 0.f, compensation = 1.f;
};

struct StateVariable
{
    float z1 = 0, z2 = 0;
    float next(float x, float a1, float a2, float a3, float damping, int type) noexcept
    {
        const float v3 = x - z2, v1 = a1 * z1 + a2 * v3, v2 = z2 + a2 * z1 + a3 * v3;
        z1 = 2.f * v1 - z1;
        z2 = 2.f * v2 - z2;
        if (type == 1)
            return damping * v1;
        if (type == 2)
            return x - damping * v1 - v2;
        return v2;
    }
};

struct ExtraPoles
{
    void mirrorLeftHistory() noexcept
    {
        right = left;
        middleState[1] = middleState[0];
    }

    void prepare(bool needed, float warp, bool morph = false) noexcept
    {
        if (!needed && !morph)
        {
            active = false;
            middleActive = false;
            return;
        }
        if (!active)
        {
            left = {};
            right = {};
            active = true;
        }
        a1 = 1.f / (1.f + warp * (warp + damping));
        a2 = warp * a1;
        a3 = warp * a2;
        if (morph)
        {
            if (!middleActive)
                middleState[0] = middleState[1] = 0.f;
            middleCoefficient = warp / (1.f + warp);
        }
        middleActive = morph;
    }

    float next(int channel, float signal, int mode, float blend, float morph = 0.f) noexcept
    {
        if (blend <= 0.f && morph <= 0.f) return signal;
        auto& state = channel == 0 ? left : right;
        const auto filtered = state.next(signal, a1, a2, a3, damping, mode);
        if (morph <= 0.f) return mix(signal, filtered, blend);
        if (mode == 1)
            return mix(signal, filtered, blend + morph * (1.f - 2.f * blend));

        // A single TPT pole provides a real intermediate order. Crossfade each neighbouring
        // pair around it, while retaining the original Butterworth pair at the steep endpoint.
        auto& z = middleState[channel];
        const auto delta = middleCoefficient * (signal - z);
        const auto low = z + delta;
        z = low + delta;
        const auto middle = mode == 2 ? signal - low : low;
        if (morph <= .5f) return mix(mix(signal, filtered, blend), middle, 2.f * morph);
        return mix(middle, mix(filtered, signal, blend), 2.f * morph - 1.f);
    }

private:
    static float mix(float first, float second, float amount) noexcept
    {
        if (amount <= 0.f) return first;
        return amount >= 1.f ? second : first + amount * (second - first);
    }

    static constexpr float damping = 1.41421356237f;
    StateVariable left, right;
    float a1 = 1.f, a2 = 0.f, a3 = 0.f;
    float middleState[2]{}, middleCoefficient = 0.f;
    bool active = false, middleActive = false;
};
}
