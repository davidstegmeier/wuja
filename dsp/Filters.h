#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>

// The EQ's and the detectors' filter: Andrew Simper's linear trapezoidal state-variable filter ("SvfLinearTrapOptimised2",
// Cytomic 2013). One structure for every shape, chosen by the output mix (m0 x + m1 band + m2 low), and stable while
// its settings move, which the dynamic bands and automation need. Header only, no JUCE, no allocation.
//
// The shapes below are bilinear designs, squeezed toward Nyquist: a bell or a high shelf above about 8 kHz comes out
// narrower and lower than its analogue section. The EQ's bells and shelves use closest() instead (further down): a
// matched design (Vicanek 2016) that keeps the analogue magnitude up to 20 kHz, run on the same SVF.
namespace xiao::filters
{
    inline constexpr double pi = 3.14159265358979323846;

    struct Coefficients
    {
        float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f;
        float m0 = 1.0f, m1 = 0.0f, m2 = 0.0f;
        float k = 1.0f;    // 1 / Q, for the normalised band-pass (k * band)
    };

    struct State
    {
        float ic1 = 0.0f, ic2 = 0.0f;
        void clear() noexcept { ic1 = ic2 = 0.0f; }
    };

    // The frequency held below Nyquist, so tan() stays finite at any rate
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

    inline Coefficients highpass (double freq, double q, double sampleRate) noexcept
    {
        const double k = 1.0 / q;
        return make (warp (freq, sampleRate), k, 1.0, -k, -1.0);
    }

    inline Coefficients lowpass (double freq, double q, double sampleRate) noexcept
    {
        return make (warp (freq, sampleRate), 1.0 / q, 0.0, 0.0, 1.0);
    }

    // A band-pass with unity gain at its centre (k * band)
    inline Coefficients bandpass (double freq, double q, double sampleRate) noexcept
    {
        const double k = 1.0 / q;
        return make (warp (freq, sampleRate), k, 0.0, k, 0.0);
    }

    inline Coefficients bell (double freq, double q, double gainDb, double sampleRate) noexcept
    {
        const double a = std::pow (10.0, gainDb / 40.0);
        const double k = 1.0 / (q * a);
        return make (warp (freq, sampleRate), k, 1.0, k * (a * a - 1.0), 0.0);
    }

    inline Coefficients lowShelf (double freq, double q, double gainDb, double sampleRate) noexcept
    {
        const double a = std::pow (10.0, gainDb / 40.0);
        const double k = 1.0 / q;
        return make (warp (freq, sampleRate) / std::sqrt (a), k, 1.0, k * (a - 1.0), a * a - 1.0);
    }

    inline Coefficients highShelf (double freq, double q, double gainDb, double sampleRate) noexcept
    {
        const double a = std::pow (10.0, gainDb / 40.0);
        const double k = 1.0 / q;
        return make (warp (freq, sampleRate) * std::sqrt (a), k, a * a, k * (1.0 - a) * a, 1.0 - a * a);
    }

    // One sample through the filter; band and low are the raw outputs when a caller wants them
    inline float tick (const Coefficients& c, State& s, float x, float& band, float& low) noexcept
    {
        const float v3 = x - s.ic2;
        const float v1 = c.a1 * s.ic1 + c.a2 * v3;
        const float v2 = s.ic2 + c.a2 * s.ic1 + c.a3 * v3;
        s.ic1 = 2.0f * v1 - s.ic1;
        s.ic2 = 2.0f * v2 - s.ic2;
        band = v1;
        low = v2;
        return c.m0 * x + c.m1 * v1 + c.m2 * v2;
    }

    inline float tick (const Coefficients& c, State& s, float x) noexcept
    {
        float band, low;
        return tick (c, s, x, band, low);
    }

    // Butterworth sections: one at Q 0.7071 for 12 dB/oct, two (Q 0.5412 and 1.3066) for 24 dB/oct
    inline constexpr double butterworth2 = 0.70710678;
    inline constexpr double butterworth4a = 0.54119610, butterworth4b = 1.30656296;

    //==========================================================================
    // Matched bells and shelves.
    //
    // An analogue section, (n2 s^2 + n1 s + n0) / (s^2 + k s + 1) with s = j f / fn, is made digital twice: bilinear
    // (the shapes above), and matched: its poles mapped exactly (z = e^(sT)) and its zeros chosen so the magnitude is
    // the analogue one at DC, at Nyquist and at a third frequency (M. Vicanek, "Matched Second Order Digital Filters",
    // 2016). A cut is the matched boost turned upside down, since a cut bell or shelf is exactly 1 / the boost. Of the
    // designs, the one closest to the analogue magnitude at 16 frequencies up to 20 kHz is kept, so no setting is
    // ever further off than the bilinear one; the matched one wins wherever the squeeze shows.
    //
    // The bilinear transform maps analogue sections one to one onto stable biquads, so the winner runs on the same SVF:
    // its g, k and output mix are read back from the biquad (toSvf).

    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;   // a0 = 1
    };

    struct Analogue
    {
        double fn = 1000.0, k = 1.0, n2 = 1.0, n1 = 1.0, n0 = 1.0;
    };

    // The squared magnitude at f
    inline double magnitude2 (const Analogue& h, double f) noexcept
    {
        const double w = f / h.fn, w2 = w * w;
        const double re = h.n0 - h.n2 * w2, im = h.n1 * w;
        const double dr = 1.0 - w2, di = h.k * w;
        return (re * re + im * im) / std::max (1.0e-30, dr * dr + di * di);
    }

    // The squared magnitude where sin^2 (w / 2) = phi1
    inline double magnitude2 (const Biquad& q, double phi1) noexcept
    {
        const double phi0 = 1.0 - phi1, phi2 = 4.0 * phi0 * phi1;
        const auto poly = [=] (double c0, double c1, double c2)
        {
            return (c0 + c1 + c2) * (c0 + c1 + c2) * phi0 + (c0 - c1 + c2) * (c0 - c1 + c2) * phi1 - 4.0 * c0 * c2 * phi2;
        };
        return std::max (0.0, poly (q.b0, q.b1, q.b2)) / std::max (1.0e-30, poly (1.0, q.a1, q.a2));
    }

    // 1 / the section
    inline Biquad inverse (const Biquad& q) noexcept
    {
        return { 1.0 / q.b0, q.a1 / q.b0, q.a2 / q.b0, q.b1 / q.b0, q.b2 / q.b0 };
    }

    // The biquad an SVF runs: its analogue section, bilinear at g
    inline Biquad fromSvf (const Coefficients& c) noexcept
    {
        const double g = (double) c.a2 / (double) c.a1, k = c.k;
        const double n2 = c.m0, n1 = (double) c.m0 * k + c.m1, n0 = (double) c.m0 + c.m2;
        const double a0 = 1.0 / (g * g) + k / g + 1.0;
        return { (n2 / (g * g) + n1 / g + n0) / a0, 2.0 * (n0 - n2 / (g * g)) / a0, (n2 / (g * g) - n1 / g + n0) / a0,
                 2.0 * (1.0 - 1.0 / (g * g)) / a0, (1.0 / (g * g) - k / g + 1.0) / a0 };
    }

    // The SVF that runs a biquad; false when its poles are not stable
    inline bool toSvf (const Biquad& q, Coefficients& out) noexcept
    {
        const double p = 1.0 + q.a1 + q.a2, m = 1.0 - q.a1 + q.a2;
        if (! (p > 0.0 && m > 0.0 && q.a2 < 1.0))
            return false;
        const double g = std::sqrt (p / m), k = 2.0 * (1.0 - q.a2) / (g * m);
        const double n2 = (q.b0 - q.b1 + q.b2) / m, n0 = (q.b0 + q.b1 + q.b2) / p, n1 = 2.0 * (q.b0 - q.b2) / (g * m);
        out = make (g, k, n2, n1 - k * n2, n0 - n2);
        return true;
    }

    // The matched design, its magnitude also exact at matchHz; false when no real filter has those magnitudes
    inline bool matched (const Analogue& h, double matchHz, double sampleRate, Biquad& out) noexcept
    {
        const double zeta = 0.5 * h.k;
        const double w0 = std::min (2.0 * pi * h.fn / sampleRate, 0.95 * pi);   // a pole above Nyquist held below it
        const double e = std::exp (-zeta * w0);
        const double a1 = zeta <= 1.0 ? -2.0 * e * std::cos (std::sqrt (1.0 - zeta * zeta) * w0)
                                      : -2.0 * e * std::cosh (std::sqrt (zeta * zeta - 1.0) * w0);
        const double a2 = e * e;
        const double A0 = (1.0 + a1 + a2) * (1.0 + a1 + a2), A1 = (1.0 - a1 + a2) * (1.0 - a1 + a2), A2 = -4.0 * a2;

        const double B0 = magnitude2 (h, 0.0) * A0, B1 = magnitude2 (h, 0.5 * sampleRate) * A1;
        const double fm = std::clamp (matchHz, 1.0, 0.45 * sampleRate);
        const double phi1 = std::pow (std::sin (pi * fm / sampleRate), 2.0), phi0 = 1.0 - phi1, phi2 = 4.0 * phi0 * phi1;
        const double B2 = (magnitude2 (h, fm) * (A0 * phi0 + A1 * phi1 + A2 * phi2) - B0 * phi0 - B1 * phi1) / phi2;

        const double r0 = std::sqrt (B0), r1 = std::sqrt (B1), w = 0.5 * (r0 + r1), d = w * w + B2;
        if (d < 0.0)
            return false;
        const double b0 = 0.5 * (w + std::sqrt (d));
        if (b0 <= 0.0)
            return false;
        out = { b0, 0.5 * (r0 - r1), -B2 / (4.0 * b0), a1, a2 };
        return true;
    }

    // Where the designs are compared: 16 frequencies from 500 Hz to 20 kHz (or 0.45 of the rate), as sin^2 (w / 2)
    struct Check
    {
        std::array<double, 16> hz {}, phi1 {};

        void prepare (double sampleRate) noexcept
        {
            const double top = std::min (20000.0, 0.45 * sampleRate);
            for (size_t i = 0; i < hz.size(); ++i)
            {
                hz[i] = 500.0 * std::pow (top / 500.0, (double) i / (double) (hz.size() - 1));
                phi1[i] = std::pow (std::sin (pi * hz[i] / sampleRate), 2.0);
            }
        }

        // How far a design is from the section, at its worst: the larger of the two magnitudes over the smaller, squared
        double distance (const Biquad& q, const Analogue& h, bool cut) const noexcept
        {
            double worst = 1.0;
            for (size_t i = 0; i < hz.size(); ++i)
            {
                const double a = magnitude2 (h, hz[i]);
                const double target = cut ? 1.0 / std::max (1.0e-30, a) : a;
                const double r = magnitude2 (q, phi1[i]) / std::max (1.0e-30, target);
                worst = std::max (worst, std::max (r, 1.0 / std::max (1.0e-30, r)));
            }
            return worst;
        }
    };

    // The design closest to boost (or to 1 / boost for a cut): the bilinear one, or a matched one at one of matchAt
    inline Coefficients closest (const Coefficients& bilinear, const Analogue& boost, bool cut, std::initializer_list<double> matchAt,
                                 const Check& check, double sampleRate) noexcept
    {
        Coefficients best = bilinear;
        double nearest = check.distance (fromSvf (bilinear), boost, cut);
        for (const double hz : matchAt)
        {
            Biquad q;
            if (! matched (boost, hz, sampleRate, q))
                continue;
            if (cut)
                q = inverse (q);
            Coefficients c;
            if (! toSvf (q, c))
                continue;
            if (const double d = check.distance (q, boost, cut); d < nearest)
            {
                nearest = d;
                best = c;
            }
        }
        return best;
    }

    // The analogue sections of the EQ's boosts (gain 0 dB or above), as the bilinear shapes above make them
    inline Analogue bellSection (double freq, double q, double gainDb) noexcept
    {
        const double a = std::pow (10.0, std::abs (gainDb) / 40.0), k = 1.0 / (q * a);
        return { freq, k, 1.0, k * a * a, 1.0 };
    }

    inline Analogue highShelfSection (double freq, double q, double gainDb) noexcept
    {
        const double a = std::pow (10.0, std::abs (gainDb) / 40.0), k = 1.0 / q;
        return { freq * std::sqrt (a), k, a * a, k * a, 1.0 };
    }

    inline Analogue lowShelfSection (double freq, double q, double gainDb) noexcept
    {
        const double a = std::pow (10.0, std::abs (gainDb) / 40.0), k = 1.0 / q;
        return { freq / std::sqrt (a), k, 1.0, k * a, a * a };
    }

    // The EQ's matched shapes. A bell is matched at its centre; a shelf at its middle or nearer the plateau's start,
    // whichever comes closest
    inline Coefficients matchedBell (double freq, double q, double gainDb, double sampleRate, const Check& check) noexcept
    {
        return closest (bell (freq, q, gainDb, sampleRate), bellSection (freq, q, gainDb), gainDb < 0.0, { freq }, check, sampleRate);
    }

    inline Coefficients matchedHighShelf (double freq, double q, double gainDb, double sampleRate, const Check& check) noexcept
    {
        return closest (highShelf (freq, q, gainDb, sampleRate), highShelfSection (freq, q, gainDb), gainDb < 0.0,
                        { 0.5 * freq, 0.7 * freq, freq }, check, sampleRate);
    }

    inline Coefficients matchedLowShelf (double freq, double q, double gainDb, double sampleRate, const Check& check) noexcept
    {
        return closest (lowShelf (freq, q, gainDb, sampleRate), lowShelfSection (freq, q, gainDb), gainDb < 0.0,
                        { 2.0 * freq, freq / 0.7, freq }, check, sampleRate);
    }
}
