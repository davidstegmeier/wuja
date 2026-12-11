#include "companion/dsp/Fft.h"

#include <cmath>

namespace xiao::companion
{
namespace
{
    constexpr double pi = 3.14159265358979323846;
}

void ComplexFft::prepare (int size)
{
    n = size;
    int bits = 0;
    while ((1 << bits) < n)
        ++bits;
    swapA.clear();
    swapB.clear();
    reversal.assign ((size_t) n, 0);
    for (int i = 0; i < n; ++i)
    {
        int r = 0;
        for (int b = 0; b < bits; ++b)
            r |= ((i >> b) & 1) << (bits - 1 - b);
        reversal[(size_t) i] = r;
        if (r > i)
        {
            swapA.push_back (i);
            swapB.push_back (r);
        }
    }
    twiddleRe.assign ((size_t) std::max (0, n - 4), 0.0f);
    twiddleIm.assign ((size_t) std::max (0, n - 4), 0.0f);
    for (int half = 4; half < n; half <<= 1)
        for (int k = 0; k < half; ++k)
        {
            const double a = -pi * k / half;
            twiddleRe[(size_t) (half - 4 + k)] = (float) std::cos (a);
            twiddleIm[(size_t) (half - 4 + k)] = (float) std::sin (a);
        }
}

void ComplexFft::forward (float* re, float* im) const noexcept
{
    const int count = (int) swapA.size();
    for (int s = 0; s < count; ++s)
    {
        const int a = swapA[(size_t) s], b = swapB[(size_t) s];
        const float tr = re[a], ti = im[a];
        re[a] = re[b];
        im[a] = im[b];
        re[b] = tr;
        im[b] = ti;
    }
    forwardFromReversed (re, im);
}

void ComplexFft::forwardFromReversed (float* re, float* im) const noexcept
{
    // The first two stages as one radix-4 pass: twiddles 1 and -j only
    for (int i = 0; i < n; i += 4)
    {
        const float r0 = re[i] + re[i + 1], i0 = im[i] + im[i + 1];
        const float r1 = re[i] - re[i + 1], i1 = im[i] - im[i + 1];
        const float r2 = re[i + 2] + re[i + 3], i2 = im[i + 2] + im[i + 3];
        const float r3 = re[i + 2] - re[i + 3], i3 = im[i + 2] - im[i + 3];
        re[i] = r0 + r2;
        im[i] = i0 + i2;
        re[i + 2] = r0 - r2;
        im[i + 2] = i0 - i2;
        // -j x (r3 + j i3) = i3 - j r3
        re[i + 1] = r1 + i3;
        im[i + 1] = i1 - r3;
        re[i + 3] = r1 - i3;
        im[i + 3] = i1 + r3;
    }
    for (int half = 4; half < n; half <<= 1)
    {
        const float* __restrict wr = twiddleRe.data() + (half - 4);
        const float* __restrict wi = twiddleIm.data() + (half - 4);
        for (int start = 0; start < n; start += 2 * half)
        {
            float* __restrict ar = re + start;
            float* __restrict ai = im + start;
            float* __restrict br = re + start + half;
            float* __restrict bi = im + start + half;
            for (int k = 0; k < half; ++k)
            {
                const float tr = wr[k] * br[k] - wi[k] * bi[k];
                const float ti = wr[k] * bi[k] + wi[k] * br[k];
                const float xr = ar[k], xi = ai[k];
                br[k] = xr - tr;
                bi[k] = xi - ti;
                ar[k] = xr + tr;
                ai[k] = xi + ti;
            }
        }
    }
}

void RealFft::prepare (int size)
{
    n = size;
    half.prepare (n / 2);
    splitRe.assign ((size_t) n / 4 + 1, 0.0f);
    splitIm.assign ((size_t) n / 4 + 1, 0.0f);
    for (int k = 0; k <= n / 4; ++k)
    {
        const double a = -2.0 * pi * k / n;
        splitRe[(size_t) k] = (float) std::cos (a);
        splitIm[(size_t) k] = (float) std::sin (a);
    }
}

void RealFft::forward (const float* in, float* re, float* im, float* work) const noexcept
{
    const int m = n / 2;
    float* zr = work;
    float* zi = work + m;
    for (int i = 0; i < m; ++i)
    {
        zr[i] = in[2 * i];
        zi[i] = in[2 * i + 1];
    }
    half.forward (zr, zi);
    split (zr, zi, re, im);
}

void RealFft::forwardWindowed (const float* in, const float* window, float* re, float* im, float* work) const noexcept
{
    const int m = n / 2;
    float* zr = work;
    float* zi = work + m;
    for (int i = 0; i < m; ++i)
    {
        const int r = half.reversed (i);
        zr[r] = in[2 * i] * window[2 * i];
        zi[r] = in[2 * i + 1] * window[2 * i + 1];
    }
    half.forwardFromReversed (zr, zi);
    split (zr, zi, re, im);
}

void RealFft::split (const float* zr, const float* zi, float* re, float* im) const noexcept
{
    const int m = n / 2;
    re[0] = zr[0] + zi[0];
    im[0] = 0.0f;
    re[m] = zr[0] - zi[0];
    im[m] = 0.0f;
    for (int k = 1; k <= n / 4; ++k)
    {
        const int j = m - k;
        // E = (Z_k + conj Z_j) / 2, O = (Z_k - conj Z_j) / 2j; X_k = E + W^k O, X_j = conj (E - W^k O)
        const float er = 0.5f * (zr[k] + zr[j]), ei = 0.5f * (zi[k] - zi[j]);
        const float orr = 0.5f * (zi[k] + zi[j]), oi = -0.5f * (zr[k] - zr[j]);
        const float wr = splitRe[(size_t) k], wi = splitIm[(size_t) k];
        const float tr = wr * orr - wi * oi, ti = wr * oi + wi * orr;
        re[k] = er + tr;
        im[k] = ei + ti;
        re[j] = er - tr;
        im[j] = -(ei - ti);
    }
}

void RealFft::inverse (float* re, float* im, float* out, float* work) const noexcept
{
    const int m = n / 2;
    float* zr = work;
    float* zi = work + m;
    // Z_k = A + jB, Z_j = conj (A - jB), with A = X_k + conj X_j and B = conj (W^k) (X_k - conj X_j): twice the half-size
    // spectrum, so the unscaled inverse below gives n x the signal
    zr[0] = re[0] + re[m];
    zi[0] = re[0] - re[m];
    for (int k = 1; k <= n / 4; ++k)
    {
        const int j = m - k;
        const float ar = re[k] + re[j], ai = im[k] - im[j];
        const float dr = re[k] - re[j], di = im[k] + im[j];
        const float wr = splitRe[(size_t) k], wi = -splitIm[(size_t) k];
        const float br = wr * dr - wi * di, bi = wr * di + wi * dr;
        // A + jB = (ar - bi) + j (ai + br); A - jB = (ar + bi) + j (ai - br)
        zr[k] = ar - bi;
        zi[k] = ai + br;
        zr[j] = ar + bi;
        zi[j] = -(ai - br);
    }
    half.inverse (zr, zi);
    for (int i = 0; i < m; ++i)
    {
        out[2 * i] = zr[i];
        out[2 * i + 1] = zi[i];
    }
}
}
