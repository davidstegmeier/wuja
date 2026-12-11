#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

// LISTEN's and MASK's ears: a radix-2 FFT, a Hann window, and fractional-octave bands read off a spectrum as mean
// squares (the part of the signal's mean square that lies in each band). Allocation in prepare() only. No JUCE.
namespace xiao::extras
{
inline constexpr double pi = 3.14159265358979323846;

// The power of two nearest to seconds x the sample rate (so a frame is about as long at every rate)
inline int fftSizeFor (double seconds, double sampleRate) noexcept
{
    const double want = std::max (64.0, seconds * sampleRate);
    int n = 64;
    while ((double) n * 1.4142135623730951 < want)
        n <<= 1;
    return n;
}

class Fft
{
public:
    void prepare (int size)
    {
        n = size;
        bits = 0;
        while ((1 << bits) < n)
            ++bits;
        twiddle.resize ((size_t) n / 2);
        for (int k = 0; k < n / 2; ++k)
            twiddle[(size_t) k] = std::polar (1.0, -2.0 * pi * k / n);
        reversed.resize ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                r |= ((i >> b) & 1) << (bits - 1 - b);
            reversed[(size_t) i] = r;
        }
    }

    int size() const noexcept { return n; }

    // In place, forward (e^-j)
    void forward (std::complex<double>* data) const noexcept
    {
        for (int i = 0; i < n; ++i)
            if (const int r = reversed[(size_t) i]; r > i)
                std::swap (data[i], data[r]);
        for (int len = 2; len <= n; len <<= 1)
        {
            const int half = len / 2, step = n / len;
            for (int start = 0; start < n; start += len)
                for (int k = 0; k < half; ++k)
                {
                    const auto t = twiddle[(size_t) (k * step)] * data[start + k + half];
                    data[start + k + half] = data[start + k] - t;
                    data[start + k] += t;
                }
        }
    }

private:
    int n = 0, bits = 0;
    std::vector<std::complex<double>> twiddle;
    std::vector<int> reversed;
};

// Periodic Hann, n long
inline void hann (std::vector<double>& w, int n)
{
    w.resize ((size_t) n);
    for (int i = 0; i < n; ++i)
        w[(size_t) i] = 0.5 - 0.5 * std::cos (2.0 * pi * i / n);
}

// Fractional-octave bands over an FFT's bins. A band is its bins whose centres lie between its edges; a band too narrow
// for any takes the nearest one. power() turns |X|^2 summed over a band's bins (Hann window) into a mean square.
class Bands
{
public:
    // count bands, perOctave to the octave, the first centred on firstHz
    void prepare (double firstHz, int perOctave, int count, int fftSize, double sampleRate)
    {
        n = fftSize;
        centres.resize ((size_t) count);
        from.resize ((size_t) count);
        to.resize ((size_t) count);
        const double binHz = sampleRate / n;
        const double halfStep = std::pow (2.0, 0.5 / perOctave);
        for (int b = 0; b < count; ++b)
        {
            const double c = firstHz * std::pow (2.0, (double) b / perOctave);
            centres[(size_t) b] = c;
            int lo = (int) std::ceil (c / halfStep / binHz);
            int hi = (int) std::ceil (c * halfStep / binHz);   // one past the last
            lo = std::clamp (lo, 1, n / 2);
            hi = std::clamp (hi, 1, n / 2);
            if (hi <= lo)
            {
                lo = std::clamp ((int) std::lround (c / binHz), 1, n / 2 - 1);
                hi = lo + 1;
            }
            from[(size_t) b] = lo;
            to[(size_t) b] = hi;
        }
        // Hann: the sum of w^2 is 3n/8; a one-sided sum of |X|^2 over all bins is n (3n/8) / 2 times the mean square
        scale = 16.0 / (3.0 * (double) n * (double) n);
    }

    int count() const noexcept { return (int) centres.size(); }
    double centre (int b) const noexcept { return centres[(size_t) b]; }
    int firstBin (int b) const noexcept { return from[(size_t) b]; }
    int endBin (int b) const noexcept { return to[(size_t) b]; }

    // The mean square in band b of a spectrum's squared magnitudes
    template <typename Magnitude2>
    double power (int b, Magnitude2&& magnitude2) const noexcept
    {
        double sum = 0.0;
        for (int k = from[(size_t) b]; k < to[(size_t) b]; ++k)
            sum += magnitude2 (k);
        return sum * scale;
    }

private:
    int n = 0;
    double scale = 1.0;
    std::vector<double> centres;
    std::vector<int> from, to;
};

inline double toDb (double power) noexcept { return 10.0 * std::log10 (std::max (power, 1.0e-20)); }
}
