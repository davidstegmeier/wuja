#include "companion/dsp/BandAnalyser.h"
#include "companion/dsp/Fast.h"

#include <algorithm>
#include <cmath>

namespace xiao::companion
{
namespace
{
    constexpr double pi = 3.14159265358979323846;

    float ramp (float x, float from, float to) noexcept { return std::clamp ((x - from) / (to - from), 0.0f, 1.0f); }

    // The power of two nearest seconds x the rate (on a log scale), as Spectrum.h's fftSizeFor
    int sizeFor (double seconds, double sampleRate) noexcept
    {
        const double want = std::max (64.0, seconds * sampleRate);
        int n = 64;
        while ((double) n * 1.4142135623730951 < want)
            n <<= 1;
        return n;
    }
}

double BandAnalyser::erbNumber (double hz) noexcept { return 21.4 * std::log10 (1.0 + 0.00437 * hz); }
double BandAnalyser::fromErbNumber (double erb) noexcept { return (std::pow (10.0, erb / 21.4) - 1.0) / 0.00437; }

double BandAnalyser::centreHz (int band) noexcept
{
    const double lo = erbNumber (lowestCentreHz), hi = erbNumber (highestCentreHz);
    return fromErbNumber (lo + (hi - lo) * (double) band / (numBands - 1));
}

double BandAnalyser::edgeHz (int edge) noexcept
{
    const double lo = erbNumber (lowestCentreHz), hi = erbNumber (highestCentreHz);
    return fromErbNumber (lo + (hi - lo) * ((double) edge - 0.5) / (numBands - 1));
}

void BandAnalyser::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    hopSize = vocalmap::hopFor (sr);
    const int shortest = std::max (2 * hopSize, sizeFor (shortSeconds, sr));
    // The short window at the host's rate; the middle one at half of it, the long one at an eighth
    constexpr std::array<int, 3> factors { 1, 2, 8 };
    for (int w = 0; w < 3; ++w)
    {
        auto& win = windows[(size_t) w];
        sizes[(size_t) w] = shortest << w;
        win.factor = factors[(size_t) w];
        win.size = sizes[(size_t) w] / win.factor;
        win.every = 1 << w;
        win.phase = w == 0 ? 0 : (w == 1 ? 1 : 2);   // the two long ones on different hops
        win.fft.prepare (win.size);
        win.shape.resize ((size_t) win.size);
        for (int i = 0; i < win.size; ++i)
            win.shape[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * pi * i / win.size));
        // Hann: the sum of w^2 is 3n/8, so a one-sided sum of |X|^2 is n (3n/8) / 2 times the mean square
        win.scale = 16.0 / (3.0 * (double) win.size * (double) win.size);
        // Three boxcars of `factor` convolved: a CIC filter's response, unity at DC, nulls on the folding frequencies
        std::vector<double> box ((size_t) win.factor, 1.0 / win.factor), taps { 1.0 };
        for (int pass = 0; pass < 3; ++pass)
        {
            std::vector<double> next (taps.size() + box.size() - 1, 0.0);
            for (size_t i = 0; i < taps.size(); ++i)
                for (size_t j = 0; j < box.size(); ++j)
                    next[i + j] += taps[i] * box[j];
            taps = next;
        }
        win.taps.resize (taps.size());
        for (size_t i = 0; i < taps.size(); ++i)
            win.taps[i] = (float) taps[i];
        win.ring.assign (win.factor > 1 ? (size_t) win.size * 2 : 0, 0.0f);
        spectrum[(size_t) w].assign ((size_t) win.size / 2 + 1, 0.0f);
    }
    ringSize = 2 * shortest;   // the short window and the filters' history
    ring.assign ((size_t) ringSize * 2, 0.0f);
    int biggest = 0;
    for (const auto& win : windows)
        biggest = std::max (biggest, win.size);
    work.assign ((size_t) biggest, 0.0f);
    specRe.assign ((size_t) biggest / 2 + 1, 0.0f);
    specIm.assign ((size_t) biggest / 2 + 1, 0.0f);

    // Each band on the shortest window it spans minBins of; each bin weighted by how much of it lies in the band
    for (int b = 0; b < numBands; ++b)
    {
        const double lo = edgeHz (b), hi = edgeHz (b + 1);
        int w = 0;
        while (w < 2 && (hi - lo) / (sr / sizes[(size_t) w]) < minBins)
            ++w;
        windowOf[(size_t) b] = w;
        const double hz = centreHz (b);
        sibilant[(size_t) b] = hz >= 4000.0 && hz <= 16000.0;
        voiceBody[(size_t) b] = hz >= 100.0 && hz <= 3000.0;
        auto& r = reach[(size_t) b];
        r = Reach {};
        r.window = w;
        const auto& win = windows[(size_t) w];
        const double binHz = sr / sizes[(size_t) w];
        const int top = win.size / 2;   // bins 1 .. top - 1 (no DC, no Nyquist)
        r.from = std::clamp ((int) std::floor (lo / binHz + 0.5), 1, top);
        r.to = std::clamp ((int) std::floor (hi / binHz + 0.5) + 1, r.from, std::min (top, r.from + (int) r.weight.size()));
        for (int k = r.from; k < r.to; ++k)
        {
            const double a = std::max (lo, (k - 0.5) * binHz), z = std::min (hi, (k + 0.5) * binHz);
            r.weight[(size_t) (k - r.from)] = (float) std::max (0.0, (z - a) / binHz);
        }
    }

    // Calibration: a sine of amplitude 1 at each band's centre reads 0.5 (its mean square), averaged over four phases. The
    // sine goes the way the audio does: through the window's filter, its window and its FFT
    {
        std::vector<float> x ((size_t) sizes[2] + 64), frame ((size_t) biggest);
        for (int b = 0; b < numBands; ++b)
        {
            auto& r = reach[(size_t) b];
            auto& win = windows[(size_t) r.window];
            const double hz = centreHz (b);
            const int span = sizes[(size_t) r.window], lead = 3 * win.factor;
            double sum = 0.0;
            for (int p = 0; p < 4; ++p)
            {
                for (int i = 0; i < span + lead; ++i)
                    x[(size_t) i] = (float) std::sin (2.0 * pi * hz * i / sr + 0.25 * pi * p);
                for (int i = 0; i < win.size; ++i)
                {
                    const int at = lead + i * win.factor + win.factor - 1;
                    double y = 0.0;
                    for (size_t k = 0; k < win.taps.size(); ++k)
                        y += win.taps[k] * x[(size_t) (at - (int) k)];
                    frame[(size_t) i] = (float) y;
                }
                transform (r.window, frame.data());
                r.factor = win.scale;
                sum += readBand (r);
            }
            const double read = sum / 4.0;
            r.factor = win.scale * (hz < 0.45 * sr && read > 1.0e-12 ? 0.5 / read : 1.0);
        }
    }

    // Voicing: the middle window's power, 150 Hz to 4 kHz, back to an autocorrelation on a grid of acStep of its samples
    {
        const auto& mid = windows[1];
        const double midRate = sr / mid.factor;
        acSize = std::min (512, mid.size);
        acStep = std::max (1, mid.size / acSize);
        acFft.prepare (acSize);
        const double binHz = midRate / mid.size;
        acBinFrom = std::max (1, (int) std::ceil (harmonicFromHz / binHz));
        acBinTo = std::clamp ((int) std::floor (harmonicToHz / binHz) + 1, acBinFrom + 1, acSize / 2);
        lagFrom = std::max (2, (int) std::floor (shortestPeriod * midRate / acStep));
        lagTo = std::clamp ((int) std::ceil (longestPeriod * midRate / acStep), lagFrom + 2, acSize / 2 - 2);
        acRe.assign ((size_t) acSize / 2 + 1, 0.0f);
        acIm.assign ((size_t) acSize / 2 + 1, 0.0f);
        acOut.assign ((size_t) acSize, 0.0f);
        // The window's own circular autocorrelation (what a perfectly periodic signal's falls by), normalised
        windowCorrelation.assign ((size_t) lagTo + 2, 1.0f);
        double zero = 0.0;
        for (int i = 0; i < mid.size; ++i)
            zero += (double) mid.shape[(size_t) i] * mid.shape[(size_t) i];
        for (int m = 0; m < lagTo + 2; ++m)
        {
            double c = 0.0;
            const int lag = m * acStep;
            for (int i = 0; i < mid.size; ++i)
                c += (double) mid.shape[(size_t) i] * mid.shape[(size_t) ((i + lag) % mid.size)];
            windowCorrelation[(size_t) m] = (float) std::max (1.0e-3, c / zero);
        }
    }
    reset();
}

void BandAnalyser::reset() noexcept
{
    std::fill (ring.begin(), ring.end(), 0.0f);
    for (auto& win : windows)
    {
        std::fill (win.ring.begin(), win.ring.end(), 0.0f);
        win.written = 0;
    }
    for (auto& s : spectrum)
        std::fill (s.begin(), s.end(), 0.0f);
    written = 0;
    hops = 0;
    power.fill (0.0);
    levels.fill (vocalmap::floorDb);
    harmonic = 0.0f;
    voicedScore = 0.0f;
}

void BandAnalyser::decimate (Window& w, const float* x, int count) noexcept
{
    const float* taps = w.taps.data();
    const int length = (int) w.taps.size();
    for (int at = w.factor - 1; at < count; at += w.factor)
    {
        const float* newest = x + at;
        float y = 0.0f;
        for (int k = 0; k < length; ++k)
            y += taps[k] * newest[-k];
        w.ring[(size_t) w.written] = y;
        w.ring[(size_t) (w.written + w.size)] = y;
        if (++w.written == w.size)
            w.written = 0;
    }
}

void BandAnalyser::transform (int index, const float* frameStart) noexcept
{
    auto& w = windows[(size_t) index];
    w.fft.forwardWindowed (frameStart, w.shape.data(), specRe.data(), specIm.data(), work.data());
    const float* re = specRe.data();
    const float* im = specIm.data();
    float* out = spectrum[(size_t) index].data();
    for (int k = 0; k <= w.size / 2; ++k)
        out[k] = re[k] * re[k] + im[k] * im[k];
}

double BandAnalyser::readBand (const Reach& r) const noexcept
{
    const float* s = spectrum[(size_t) r.window].data() + r.from;
    const float* w = r.weight.data();
    float sum = 0.0f;
    for (int k = 0; k < r.to - r.from; ++k)
        sum += w[k] * s[k];
    return (double) sum * r.factor;
}

void BandAnalyser::readVoicing() noexcept
{
    const auto& s = spectrum[1];
    std::fill (acRe.begin(), acRe.end(), 0.0f);
    std::fill (acIm.begin(), acIm.end(), 0.0f);
    for (int k = acBinFrom; k < acBinTo; ++k)
        acRe[(size_t) k] = s[(size_t) k];
    acFft.inverse (acRe.data(), acIm.data(), acOut.data(), work.data());
    const float zero = acOut[0];
    if (! (zero > 1.0e-20f))
    {
        harmonic = 0.0f;
        return;
    }
    const auto at = [this, zero] (int m) { return acOut[(size_t) m] / zero / windowCorrelation[(size_t) m]; };
    float best = 0.0f;
    for (int m = lagFrom; m <= lagTo; ++m)
    {
        const float c = at (m), before = at (m - 1), after = at (m + 1);
        if (c > best && c >= before && c > after)
        {
            // The peak between grid points: a parabola through the three
            const float curve = before - 2.0f * c + after;
            const float top = curve < 0.0f ? c - 0.125f * (after - before) * (after - before) / curve : c;
            best = std::max (best, top);
        }
    }
    harmonic = std::clamp (best, 0.0f, 1.0f);
}

void BandAnalyser::analyse (const float* mid, vocalmap::VocalFrame& out) noexcept
{
    double square = 0.0;
    for (int i = 0; i < hopSize; ++i)
    {
        const float x = mid != nullptr ? fast::sane (mid[i]) : 0.0f;
        square += (double) x * x;
        ring[(size_t) written] = x;
        ring[(size_t) (written + ringSize)] = x;
        if (++written == ringSize)
            written = 0;
    }
    const float levelDb = fast::powerDb ((float) (square / hopSize));
    const float* newest = ring.data() + written + ringSize - hopSize;   // this hop, its history before it
    for (int w = 1; w < 3; ++w)
        decimate (windows[(size_t) w], newest, hopSize);

    bool midDone = false;
    for (int w = 0; w < 3; ++w)
    {
        auto& win = windows[(size_t) w];
        if (hops % win.every != win.phase % win.every)
            continue;
        transform (w, w == 0 ? ring.data() + written + ringSize - win.size : win.ring.data() + win.written);
        midDone = midDone || w == 1;
        for (int b = 0; b < numBands; ++b)
            if (reach[(size_t) b].window == w)
            {
                power[(size_t) b] = readBand (reach[(size_t) b]);
                levels[(size_t) b] = fast::powerDb ((float) power[(size_t) b]);
            }
    }
    ++hops;

    if (voicing && midDone)
    {
        readVoicing();
        double top = 0.0, body = 0.0;
        for (int b = 0; b < numBands; ++b)
        {
            top += sibilant[(size_t) b] ? power[(size_t) b] : 0.0;
            body += voiceBody[(size_t) b] ? power[(size_t) b] : 0.0;
        }
        const float sibilantDb = fast::powerDb ((float) top) - fast::powerDb ((float) body);
        voicedScore = ramp (harmonic, voicedFrom, voicedFull) * ramp (levelDb, quietDb, loudEnoughDb)
                    * (1.0f - ramp (sibilantDb, sibilantFromDb, sibilantFullDb));
    }
    else if (! voicing)
        voicedScore = 0.0f;

    out.levelDb = std::max (levelDb, vocalmap::floorDb);
    for (int b = 0; b < numBands; ++b)
        out.bandsDb[b] = vocalmap::encodeDb (levels[(size_t) b]);
    out.voiced = (std::uint8_t) std::lround (255.0f * voicedScore);
}
}
