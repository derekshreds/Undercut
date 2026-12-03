#pragma once
#include <cmath>

namespace studio::metering
{
// BS.1770 K-weighting stages, bilinear-prewarped for the processing rate.
template <class Filter> void designKWeighting(Filter &shelf, Filter &highpass, double rate) noexcept
{
    constexpr double pi = 3.14159265358979323846;
    const double t = std::tan(pi * 1681.974450955533 / rate), t2 = t * t;
    const double damping = t / .7071752369554196;
    const double high = std::pow(10., 3.999843853973347 / 20.);
    const double middle = std::pow(high, .4996667741545416);
    const double normal = 1. / (1. + damping + t2);
    shelf.b0 = (high + middle * damping + t2) * normal;
    shelf.b1 = 2. * (t2 - high) * normal;
    shelf.b2 = (high - middle * damping + t2) * normal;
    shelf.a1 = 2. * (t2 - 1.) * normal;
    shelf.a2 = (1. - damping + t2) * normal;
    const double pole = std::tan(pi * 38.13547087602444 / rate), pole2 = pole * pole;
    const double loss = pole / .5003270373238773, den = 1. + loss + pole2;
    highpass.b0 = 1.;
    highpass.b1 = -2.;
    highpass.b2 = 1.;
    highpass.a1 = 2. * (pole2 - 1.) / den;
    highpass.a2 = (1. - loss + pole2) / den;
}
} // namespace studio::metering
