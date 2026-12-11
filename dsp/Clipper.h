#pragma once

#include <algorithm>
#include <cmath>

// LOUD's clipper. In units of its threshold: straight up to 1 - knee, then a quadratic knee that reaches the threshold
// with zero slope at 1 + knee, flat above; knee 0 is a hard clip. It runs oversampled, and with first-order
// antiderivative anti-aliasing (ADAA) at HQ: the output is the mean of the curve between two input samples, from its
// integral, which takes most of what oversampling leaves of the aliasing. The threshold may move every sample.
namespace hong
{
    // A knee of 0 never reaches the knee's division (no input lies strictly inside it); the hard clip is spelled out
    // so a compiler that sees a constant 0 knee does not warn about dividing by it. The results are the same.
    inline double clipCurve (double u, double knee) noexcept
    {
        const double v = std::abs (u), a = 1.0 - knee, b = 1.0 + knee;
        if (knee <= 0.0)
            return std::copysign (std::min (v, 1.0), u);
        const double y = v <= a ? v : v >= b ? 1.0 : v - (v - a) * (v - a) / (4.0 * knee);
        return std::copysign (y, u);
    }

    inline double clipIntegral (double u, double knee) noexcept   // the antiderivative, even, 0 at 0
    {
        const double v = std::abs (u), a = 1.0 - knee, b = 1.0 + knee;
        if (knee <= 0.0)
            return v <= 1.0 ? 0.5 * v * v : 0.5 + (v - 1.0);
        if (v <= a)
            return 0.5 * v * v;
        if (v < b)
            return 0.5 * v * v - (v - a) * (v - a) * (v - a) / (12.0 * knee);
        return 0.5 * b * b - knee * knee * (2.0 / 3.0) + (v - b);
    }

    struct Clipper
    {
        double knee = 0.25;
        bool antiAlias = true;
        double lastU = 0.0, lastF = 0.0;

        void reset() noexcept { lastU = lastF = 0.0; }

        float process (float x, double threshold) noexcept
        {
            const double u = x / threshold;
            if (! antiAlias)
                return (float) (threshold * clipCurve (u, knee));

            const double f = clipIntegral (u, knee), du = u - lastU;
            const double y = std::abs (du) > 1.0e-6 ? (f - lastF) / du : clipCurve (0.5 * (u + lastU), knee);
            lastU = u;
            lastF = f;
            return (float) (threshold * y);
        }
    };
}
