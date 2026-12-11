#pragma once

#include <vector>

// XIAO CUT's FFTs (the companion, stage E: docs/COMPANION.md): float, split real and imaginary parts, so the butterflies'
// inner loops run over contiguous memory and the compiler can vectorise them. Iterative radix 2, decimation in time, the
// first two stages fused (they need no multiplications), one twiddle table per stage. Allocation in prepare() only; no
// JUCE.
//
// ComplexFft: n points, in place, forward e^-j, inverse unscaled (forward then inverse is n x the input).
// RealFft: n real points through a complex FFT of n / 2, the n / 2 + 1 bins of the one-sided spectrum out (bin 0's and
// bin n / 2's imaginary parts are 0), and back; inverse (forward (x)) is n x x.
namespace xiao::companion
{
class ComplexFft
{
public:
    void prepare (int size);   // a power of two, 4 or more; allocates
    int size() const noexcept { return n; }

    void forward (float* re, float* im) const noexcept;
    void inverse (float* re, float* im) const noexcept { forward (im, re); }   // the conjugate trick: re and im swapped
    // The same, its input already in bit-reversed order (point i at reversed (i)), so no permutation pass is needed
    void forwardFromReversed (float* re, float* im) const noexcept;
    int reversed (int i) const noexcept { return reversal[(size_t) i]; }

private:
    int n = 0;
    std::vector<int> reversal;                 // i, its bits reversed
    std::vector<int> swapA, swapB;             // the bit-reversal permutation's swaps
    std::vector<float> twiddleRe, twiddleIm;   // stage by stage: half = 4, 8, ... n / 2, each half long
};

class RealFft
{
public:
    void prepare (int size);   // a power of two, 8 or more; allocates
    int size() const noexcept { return n; }

    // in: size() samples. re, im: size() / 2 + 1 bins each. work: size() floats of scratch
    void forward (const float* in, float* re, float* im, float* work) const noexcept;
    // The same of in x window (both size() long), the windowing, the even and odd split and the permutation in one pass
    void forwardWindowed (const float* in, const float* window, float* re, float* im, float* work) const noexcept;
    // re, im: size() / 2 + 1 bins (destroyed). out: size() samples (n x the signal). work: size() floats of scratch
    void inverse (float* re, float* im, float* out, float* work) const noexcept;

private:
    void split (const float* zr, const float* zi, float* re, float* im) const noexcept;

    int n = 0;
    ComplexFft half;
    std::vector<float> splitRe, splitIm;      // e^-j 2 pi k / n, k < n / 4 + 1
};
}
