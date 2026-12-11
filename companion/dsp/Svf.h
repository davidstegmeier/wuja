#pragma once

#include <algorithm>
#include <cmath>

// XIAO CUT's bells (the companion, stage E): Andrew Simper's linear trapezoidal state-variable filter
// ("SvfLinearTrapOptimised2", Cytomic 2013), copied from XIAO's engine (src/dsp/Filters.h, the bell RESONANCE runs) so
// the companion depends on none of XIAO's engine headers. Minimum phase, stable while its settings move. Header only, no
// JUCE, no allocation.
namespace xiao::companion::svf
{
inline constexpr double pi = 3.14159265358979323846;

struct Coefficients
{
    float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f;
    float m0 = 1.0f, m1 = 0.0f, m2 = 0.0f;
    float k = 1.0f;
};

struct State
{
    float ic1 = 0.0f, ic2 = 0.0f;
};

inline double warp (double freq, double sampleRate) noexcept
{
    const double f = std::clamp (freq, 1.0, 0.49 * sampleRate);
    return std::tan (pi * f / sampleRate);
}

inline Coefficients make (double g, double k, double m0, double m1, double m2) noexcept
{
    Coefficients c;
    const double a1 = 1.0 / (1.0 + g * (g + k));
    c.a1 = (float) a1;
    c.a2 = (float) (g * a1);
    c.a3 = (float) (g * g * a1);
    c.m0 = (float) m0;
    c.m1 = (float) m1;
    c.m2 = (float) m2;
    c.k = (float) k;
    return c;
}

// A bell of gainDb at freq, Q (as RESONANCE's: k = 1 / (Q A))
inline Coefficients bell (double freq, double q, double gainDb, double sampleRate) noexcept
{
    const double a = std::pow (10.0, gainDb / 40.0);
    const double k = 1.0 / (q * a);
    return make (warp (freq, sampleRate), k, 1.0, k * (a * a - 1.0), 0.0);
}

inline float tick (const Coefficients& c, State& s, float x) noexcept
{
    const float v3 = x - s.ic2;
    const float v1 = c.a1 * s.ic1 + c.a2 * v3;
    const float v2 = s.ic2 + c.a2 * s.ic1 + c.a3 * v3;
    s.ic1 = 2.0f * v1 - s.ic1;
    s.ic2 = 2.0f * v2 - s.ic2;
    return c.m0 * x + c.m1 * v1 + c.m2 * v2;
}

// The squared magnitude at hz of what the SVF runs (its analogue section, bilinear at g)
inline double magnitude2 (const Coefficients& c, double hz, double sampleRate) noexcept
{
    const double g = (double) c.a2 / (double) c.a1, k = c.k;
    const double n2 = c.m0, n1 = (double) c.m0 * k + c.m1, n0 = (double) c.m0 + c.m2;
    // s = j w with w the warped frequency over g: H (s) = (n2 s^2 + n1 g s + n0 g^2) / (s^2 + k g s + g^2)
    const double w = std::tan (pi * std::clamp (hz, 1.0, 0.499 * sampleRate) / sampleRate);
    const double re = n0 * g * g - n2 * w * w, im = n1 * g * w;
    const double dr = g * g - w * w, di = k * g * w;
    return (re * re + im * im) / std::max (1.0e-30, dr * dr + di * di);
}
}
