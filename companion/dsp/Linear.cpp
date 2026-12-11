#include "companion/dsp/Linear.h"

#include <algorithm>
#include <cmath>

namespace xiao::companion
{
namespace
{
    constexpr double pi = 3.14159265358979323846;
}

int LinearCarve::sizeFor (double sampleRate) noexcept
{
    const double want = std::max (256.0, windowSeconds * (sampleRate > 0.0 ? sampleRate : 48000.0));
    int size = 256;
    while ((double) size * 1.4142135623730951 < want)
        size <<= 1;
    return size;
}

void LinearCarve::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    n = sizeFor (sr);
    mask = 2 * n - 1;
    inL.assign ((size_t) n * 2, 0.0f);
    inR = accL = accR = inL;
    window.resize ((size_t) n);
    for (int i = 0; i < n; ++i)
        window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * pi * i / n));
    real.prepare (n);
    complex.prepare (n);
    bufRe.assign ((size_t) n, 0.0f);
    bufIm = work = bufRe;
    specRe.assign ((size_t) n / 2 + 1, 0.0f);
    specIm = keep = specRe;
    // Hann in and out at a quarter's hop overlap to 1.5; the inverse FFTs give n x the signal
    outScale = (float) (1.0 / (1.5 * n));
    binBand.assign ((size_t) n / 2 + 1, 0);
    binFrac.assign ((size_t) n / 2 + 1, 0.0f);
    const double e0 = BandAnalyser::erbNumber (BandAnalyser::lowestCentreHz);
    const double step = (BandAnalyser::erbNumber (BandAnalyser::highestCentreHz) - e0) / (BandAnalyser::numBands - 1);
    for (int k = 0; k <= n / 2; ++k)
    {
        const double pos = (BandAnalyser::erbNumber (k * sr / n) - e0) / step;
        const int band = std::clamp ((int) std::floor (pos), 0, BandAnalyser::numBands - 2);
        binBand[(size_t) k] = band;
        binFrac[(size_t) k] = (float) std::clamp (pos - band, 0.0, 1.0);
    }
    reset();
}

void LinearCarve::reset() noexcept
{
    std::fill (inL.begin(), inL.end(), 0.0f);
    std::fill (inR.begin(), inR.end(), 0.0f);
    std::fill (accL.begin(), accL.end(), 0.0f);
    std::fill (accR.begin(), accR.end(), 0.0f);
    count = 0;
}

bool LinearCarve::push (float l, float r) noexcept
{
    const auto at = (size_t) (count & mask);
    inL[at] = l;
    inR[at] = r;
    ++count;
    return count % hop() == 0;
}

float LinearCarve::binGain (const std::array<float, BandAnalyser::numBands>& bandGain, int bin) const noexcept
{
    const int b = binBand[(size_t) bin];
    return bandGain[(size_t) b] + binFrac[(size_t) bin] * (bandGain[(size_t) b + 1] - bandGain[(size_t) b]);
}

void LinearCarve::frame (const std::array<float, BandAnalyser::numBands>& bandGain, bool midOnly, const Notes* notes) noexcept
{
    const int half = n / 2;
    for (int k = 0; k <= half; ++k)
        keep[(size_t) k] = 1.0f - binGain (bandGain, k);
    if (notes != nullptr)
    {
        // NOTES: each note's Gaussian (dB) on the bins within four sigmas of it, multiplied into the gain there
        const float binHz = (float) (sr / n), floorHz = Notes::minSigmaBins * binHz;
        for (int h = 0; h < Notes::count; ++h)
        {
            const float depth = notes->db[(size_t) h], f = notes->hz[(size_t) h];
            if (depth <= Notes::idleDb)
                continue;
            const float s = Notes::sigmaHz (f, floorHz);
            const int from = std::max (0, (int) std::ceil ((f - 4.0f * s) / binHz)), to = std::min (half, (int) std::floor ((f + 4.0f * s) / binHz));
            for (int k = from; k <= to; ++k)
            {
                const float x = ((float) k * binHz - f) / s;
                const float gain = (1.0f - keep[(size_t) k]) * std::pow (10.0f, -0.05f * depth * std::exp (-0.5f * x * x));
                keep[(size_t) k] = 1.0f - gain;
            }
        }
    }
    const long long start = count - n;
    const float* w = window.data();
    if (midOnly)
    {
        for (int i = 0; i < n; ++i)
        {
            const auto at = (size_t) ((start + i) & mask);
            bufRe[(size_t) i] = 0.5f * (inL[at] + inR[at]);
        }
        real.forwardWindowed (bufRe.data(), w, specRe.data(), specIm.data(), work.data());
        for (int k = 0; k <= half; ++k)
        {
            specRe[(size_t) k] *= keep[(size_t) k];
            specIm[(size_t) k] *= keep[(size_t) k];
        }
        real.inverse (specRe.data(), specIm.data(), bufRe.data(), work.data());
        for (int i = 0; i < n; ++i)
        {
            const auto at = (size_t) ((start + i) & mask);
            const float d = bufRe[(size_t) i] * w[i] * outScale;
            accL[at] += d;
            accR[at] += d;
        }
        return;
    }
    for (int i = 0; i < n; ++i)
    {
        const auto at = (size_t) ((start + i) & mask);
        bufRe[(size_t) i] = inL[at] * w[i];
        bufIm[(size_t) i] = inR[at] * w[i];
    }
    complex.forward (bufRe.data(), bufIm.data());
    // A real gain, the same at k and n - k: both sides carried at once come back apart
    for (int k = 0; k < n; ++k)
    {
        const float g = keep[(size_t) (k <= half ? k : n - k)];
        bufRe[(size_t) k] *= g;
        bufIm[(size_t) k] *= g;
    }
    complex.inverse (bufRe.data(), bufIm.data());
    for (int i = 0; i < n; ++i)
    {
        const auto at = (size_t) ((start + i) & mask);
        accL[at] += bufRe[(size_t) i] * w[i] * outScale;
        accR[at] += bufIm[(size_t) i] * w[i] * outScale;
    }
}

void LinearCarve::pull (float& delayedL, float& delayedR, float& takenL, float& takenR) noexcept
{
    const auto at = (size_t) ((count - 1 - n) & mask);
    delayedL = inL[at];
    delayedR = inR[at];
    takenL = accL[at];
    takenR = accR[at];
    accL[at] = 0.0f;
    accR[at] = 0.0f;
}
}
