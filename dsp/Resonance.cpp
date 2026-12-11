#include "Resonance.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace evict
{
namespace filters = xiao::filters;
namespace dyn = xiao::dyn;
namespace extras = xiao::extras;
using namespace resonance;

namespace
{
    constexpr float glideMs = 10.0f;       // a bell's centre follows its peak over this (SHIV's)
    constexpr float qGlideMs = 20.0f;      // and its width over this
    constexpr float matchOctaves = 0.33f;  // a peak this near a bell in use moves it; further, it takes a free bell
    constexpr float faintOctaves = 0.125f; // a peak seen only faintly holds a bell with evidence this near it ...
    constexpr float faintShare = 0.3f;     // ... while it stands out at least this share of what the bell usually sees
    constexpr float idleDb = 0.01f;        // a bell letting go is done (and leaves the path) below this
    constexpr double butterworth8[4] { 0.50979558, 0.60134489, 0.89997622, 2.56291545 };   // the low ear's lowpass

    float sane (float x) noexcept
    {
        return std::isfinite (x) ? std::clamp (x, -inputLimit, inputLimit) : 0.0f;
    }

    float perTick (float ms, double sampleRate, int every) noexcept
    {
        const double ticks = (double) ms * 0.001 * sampleRate / every;
        return ticks <= 1.0 ? 1.0f : (float) (1.0 - std::exp (-1.0 / ticks));
    }

    // A bell's boost (gain gDb, Q q) in dB at w octaves from its centre (the analogue section) (SHIV's)
    float skirtDb (float gDb, float q, float w) noexcept
    {
        const double a = std::pow (10.0, gDb / 40.0), x = std::exp2 ((double) w), x2 = x * x, d = (1.0 - x2) * (1.0 - x2);
        const double num = d + (a / q) * (a / q) * x2, den = d + 1.0 / ((q * a) * (q * a)) * x2;
        return (float) (10.0 * std::log10 (num / den));
    }

    // What a peak is, read as a bell (SHIV's): it stood out excessDb over the opening, whose element reached baseOctaves
    // either side of it, where the bell's own skirt still lifts it; and it was widthOctaves wide where it stood readDb out
    std::pair<float, float> asBell (float excessDb, float widthOctaves, float readDb, float baseOctaves) noexcept
    {
        const double u = std::exp2 (0.5 * widthOctaves) - std::exp2 (-0.5 * widthOctaves);
        float g = excessDb, q = (float) (1.0 / std::max (u, 1.0e-3));
        for (int i = 0; i < 4; ++i)
        {
            const float lift = std::max (0.0f, skirtDb (g, q, baseOctaves));
            g = excessDb + lift;
            const double r = std::pow (10.0, (lift + readDb) / 10.0), a2 = std::pow (10.0, g / 20.0);
            const double q2 = (a2 - r / a2) / std::max (1.0e-9, u * u * (r - 1.0));
            q = (float) std::sqrt (std::max (q2, 1.0e-6));
        }
        return { g, q };
    }

    float toDb (double power) noexcept { return (float) (10.0 * std::log10 (power + 1.0e-24)); }

    // Grey-scale erosion or dilation with a flat element of half-width h (SHIV's, van Herk's from h = 3)
    template <bool dilate>
    void morph (const float* in, float* out, int from, int to, int h, float* forward, float* backward) noexcept
    {
        const auto pick = [] (float a, float b) { return dilate ? std::max (a, b) : std::min (a, b); };
        if (h < 3)
        {
            for (int i = from; i < to; ++i)
            {
                const int a = std::max (from, i - h), b = std::min (to - 1, i + h);
                float v = in[a];
                for (int j = a + 1; j <= b; ++j)
                    v = pick (v, in[j]);
                out[i] = v;
            }
            return;
        }
        const float none = dilate ? -std::numeric_limits<float>::infinity() : std::numeric_limits<float>::infinity();
        const int count = to - from, w = 2 * h + 1, padded = count + 2 * h;
        const auto at = [&] (int j) { const int k = from + j - h; return k >= from && k < to ? in[k] : none; };
        for (int start = 0; start < padded; start += w)
        {
            const int end = std::min (padded, start + w);
            forward[start] = at (start);
            for (int j = start + 1; j < end; ++j)
                forward[j] = pick (forward[j - 1], at (j));
            backward[end - 1] = at (end - 1);
            for (int j = end - 2; j >= start; --j)
                backward[j] = pick (backward[j + 1], at (j));
        }
        for (int i = 0; i < count; ++i)
            out[from + i] = pick (backward[i], forward[i + w - 1]);
    }

    float smooth (float x) noexcept
    {
        x = std::clamp (x, 0.0f, 1.0f);
        return x * x * (3.0f - 2.0f * x);
    }
}

//==============================================================================
// One ear (SHIV's analysis; its prepare() with the numbers taken from the Config)
void ResonanceEar::prepare (const Config& c, double rate)
{
    cfg = c;
    sr = rate > 0.0 && std::isfinite (rate) ? rate : 48000.0;
    n = cfg.fixedSize > 0 ? cfg.fixedSize : extras::fftSizeFor (cfg.seconds, sr);
    hop = n / 4;
    binHz = sr / n;
    levelScale = 16.0 / ((double) n * (double) n);
    averageCoef = 1.0 - std::exp (-(double) hop / (cfg.averageMs * 0.001 * sr));

    ringL.assign ((size_t) n, 0.0f);
    ringR.assign ((size_t) n, 0.0f);
    {
        int bits = 0;
        while ((1 << bits) < n)
            ++bits;
        reversed.assign ((size_t) n, 0);
        for (int i = 0; i < n; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                r |= ((i >> b) & 1) << (bits - 1 - b);
            reversed[(size_t) i] = r;
        }
        twiddleRe.clear();
        twiddleIm.clear();
        twiddleRe.reserve ((size_t) n);
        twiddleIm.reserve ((size_t) n);
        for (int len = 2; len <= n; len <<= 1)
            for (int i = 0; i < len / 2; ++i)
            {
                const auto w = std::polar (1.0, -2.0 * extras::pi * (i * (n / len)) / n);
                twiddleRe.push_back (w.real());
                twiddleIm.push_back (w.imag());
            }
    }
    spectrum.assign ((size_t) n, {});
    extras::hann (window, n);
    average.assign ((size_t) n / 2 + 1, 0.0);
    level.assign ((size_t) n / 2 + 1, -200.0f);
    jitter.assign ((size_t) n / 2 + 1, 0.0f);
    maximaOwn = maximaMoved = maximaPower = jitter;
    maximaAt.assign ((size_t) n / 2 + 1, 0);
    instant.assign ((size_t) n / 2 + 1, 0.0);
    previous = instant;
    jitterHalf = std::max (2, (int) std::lround (cfg.jitterHalfHz / binHz));
    dilated = upper = level;
    partialAt.assign ((size_t) n / 2 + 1, 0);
    partialHz.assign ((size_t) n / 2 + 1, 0.0f);
    hull.assign ((size_t) n / 2 + 1, 0);
    vertexExcess.assign ((size_t) n / 2 + 1, 0.0f);
    partialPower.assign ((size_t) n / 2 + 1, 0.0f);

    const double top = std::min ((double) cfg.gridHighHz, 0.45 * sr);
    maxFillBins = std::max (1, (int) std::lround (cfg.maxFillHz / binHz));
    bridgeMinBins = std::max (4, (int) std::lround (cfg.bridgeMinHz / binHz));
    defaultFillBins = fillBins = std::max (1, (int) std::lround (cfg.defaultFillHz / binHz));
    kFrom = std::max (1, (int) std::floor (cfg.gridLowHz / binHz) - maxFillBins - 1);
    kTo = std::min (n / 2, (int) std::ceil (top / binHz) + maxFillBins + 2);

    rippleHalf = std::max (4, (int) std::lround (cfg.rippleHalfHz / binHz));
    lagFrom = std::max (3, (int) std::ceil (cfg.lowestSpacingHz / binHz));
    lagTo = std::max (lagFrom + 2, (int) std::lround (cfg.highestSpacingHz / binHz));
    sFrom = std::max (kFrom + rippleHalf, (int) std::lround (cfg.spacingFromHz / binHz));
    sTo = std::min (kTo - rippleHalf - lagTo - 2, (int) std::lround (cfg.spacingToHz / binHz));
    runningSum.assign ((size_t) n / 2 + 2, 0.0);
    ripple.assign ((size_t) n / 2 + 1, 0.0);
    correlation.assign ((size_t) lagTo + 2, 0.0);

    points = (int) std::floor (std::log2 (top / cfg.gridLowHz) * perOctave) + 1;
    pointFrom.assign ((size_t) points, 0);
    pointTo.assign ((size_t) points, 0);
    pointBin.assign ((size_t) points, 0.0f);
    pointTop.assign ((size_t) points, kFrom);
    for (int j = 0; j < points; ++j)
    {
        const double hz = cfg.gridLowHz * std::exp2 ((double) j / perOctave);
        const double lo = hz * std::exp2 (-0.5 / perOctave), hi = hz * std::exp2 (0.5 / perOctave);
        pointFrom[(size_t) j] = std::clamp ((int) std::ceil (lo / binHz), kFrom, kTo - 1);
        pointTo[(size_t) j] = std::clamp ((int) std::ceil (hi / binHz), kFrom, kTo - 1);
        pointBin[(size_t) j] = (float) std::clamp (hz / binHz, (double) kFrom, (double) (kTo - 2));
    }
    envelope.assign ((size_t) points, -200.0f);
    eroded = base = envelope;
    excess.assign ((size_t) points, 0.0f);
    jitterGrid.assign ((size_t) points, 0.0f);
    candidates.assign ((size_t) points, 0);
    taken.assign ((size_t) points, 0);
    const int widest = std::max (maxFillBins, perOctave / 2 + 1);
    forward.assign ((size_t) (std::max (n / 2 + 1, points) + 2 * widest + 2), 0.0f);
    backward = forward;

    contextSnapshot.assign ((size_t) n / 2 + 1, 0.0f);
    contextSum.assign ((size_t) points, 0.0f);
    contextPartial = lastPartial = recurrence = standNow = partialNow = contextSum;
    lastStood.assign ((size_t) points, 0);
    const double hopMs = 1000.0 * hop / sr;
    settleHops = std::max (1, (int) std::lround (settleMs / hopMs));
    contextHops = std::max (settleHops + 1, (int) std::lround (contextMs / hopMs));

    gapFallDb = gapFallDbPerSecond * (float) hop / (float) sr;
    hopSeconds = (float) hop / (float) sr;
    clear();
}

void ResonanceEar::clear() noexcept
{
    std::fill (ringL.begin(), ringL.end(), 0.0f);
    std::fill (ringR.begin(), ringR.end(), 0.0f);
    std::fill (average.begin(), average.end(), 0.0);
    std::fill (jitter.begin(), jitter.end(), noisyJitter);
    std::fill (instant.begin(), instant.end(), 0.0);
    std::fill (previous.begin(), previous.end(), 0.0);
    std::fill (jitterGrid.begin(), jitterGrid.end(), noisyJitter);
    std::fill (envelope.begin(), envelope.end(), -200.0f);
    std::fill (excess.begin(), excess.end(), 0.0f);
    peakCount = 0;
    partialCount = 0;
    spacingHz = lowestPartialHz = partialSpacingHz = 0.0f;
    recentLoudest = -200.0f;
    inGap = true;
    hopCount = 0;
    wordStart = -1000000;
    writeAt = 0;
    hopCountdown = hop;
    stage = 0;
    nextLen = 4;
    for (auto* v : { &contextSnapshot, &contextSum, &contextPartial, &lastPartial, &recurrence, &standNow, &partialNow })
        std::fill (v->begin(), v->end(), 0.0f);
    std::fill (lastStood.begin(), lastStood.end(), (unsigned char) 0);
    contextCount = 0;
    contextSnapped = false;
    contexts = 0;
}

bool ResonanceEar::push (float l, float r) noexcept
{
    ringL[(size_t) writeAt] = l;
    ringR[(size_t) writeAt] = r;
    writeAt = (writeAt + 1) & (n - 1);
    if (--hopCountdown > 0)
        return false;
    hopCountdown = hop;
    return true;
}

// SHIV's transform(): extras::Fft's radix 2 written out on the doubles, the same bits; in two parts, the bit reversal with
// the first pass, then each further pass on its own (the passes run in the same order on the same values)
void ResonanceEar::transformBegin() noexcept
{
    auto* c = spectrum.data();
    for (int i = 0; i < n; ++i)
        if (const int r = reversed[(size_t) i]; r > i)
            std::swap (c[i], c[r]);
    double* d = reinterpret_cast<double*> (c);
    for (int i = 0; i < n; i += 2)
    {
        double* lo = d + 2 * i;
        double* hi = lo + 2;
        const double ar = lo[0], ai = lo[1], tr = hi[0] - 0.0 * hi[1], ti = 0.0 * hi[0] + hi[1];
        hi[0] = ar - tr;
        hi[1] = ai - ti;
        lo[0] = ar + tr;
        lo[1] = ai + ti;
    }
}

void ResonanceEar::transformPass (int len) noexcept
{
    double* d = reinterpret_cast<double*> (spectrum.data());
    const int half = len / 2;
    const double* wr = twiddleRe.data() + half - 1;   // the passes before used 2 + 4 + ... + len / 4 of them, after the first
    const double* wi = twiddleIm.data() + half - 1;
    for (int start = 0; start < n; start += len)
        for (int k = 0; k < half; ++k)
        {
            double* lo = d + 2 * (start + k);
            double* hi = d + 2 * (start + k + half);
            const double tr = wr[k] * hi[0] - wi[k] * hi[1], ti = wr[k] * hi[1] + wi[k] * hi[0];
            const double ar = lo[0], ai = lo[1];
            hi[0] = ar - tr;
            hi[1] = ai - ti;
            lo[0] = ar + tr;
            lo[1] = ai + ti;
        }
}

void ResonanceEar::transform() noexcept
{
    transformBegin();
    for (int len = 4; len <= n; len <<= 1)
        transformPass (len);
}

void ResonanceEar::begin() noexcept
{
    ++hopCount;
    for (int i = 0; i < n; ++i)
    {
        const int at = (writeAt + i) & (n - 1);
        spectrum[(size_t) i] = { window[(size_t) i] * ringL[(size_t) at], window[(size_t) i] * ringR[(size_t) at] };
    }
    stage = 1;
}

bool ResonanceEar::step (float lowOctave, float highOctave, float depth, float thresholdDb, int openHalf, float qMin, float qMax) noexcept
{
    switch (stage)
    {
        case 1:
            transformBegin();
            nextLen = 4;
            stage = 2;
            return false;
        case 2:
            for (int k = 0; k < passesPerStep && nextLen <= n; ++k, nextLen <<= 1)
                transformPass (nextLen);
            if (nextLen > n)
                stage = 3;
            return false;
        case 3:
            readLevels();
            stage = 4;
            return false;
        case 4:
            stage = 0;
            readShape (lowOctave, highOctave, depth, thresholdDb, openHalf, qMin, qMax);
            return true;
        default:
            return false;
    }
}

void ResonanceEar::analyse (float lowOctave, float highOctave, float depth, float thresholdDb, int openHalf, float qMin, float qMax) noexcept
{
    begin();
    while (! step (lowOctave, highOctave, depth, thresholdDb, openHalf, qMin, qMax)) {}
}

// The levels, the partials and the envelope over them
void ResonanceEar::readLevels() noexcept
{
    double loudestPower = 0.0;
    float loudestLevel = -240.0f;
    for (int k = kFrom; k < kTo; ++k)
    {
        const double p = 0.5 * (std::norm (spectrum[(size_t) k]) + std::norm (spectrum[(size_t) (n - k)])) * 0.5 * levelScale;
        double& a = average[(size_t) k];
        a += averageCoef * (p - a);
        if (a < 1.0e-30)
            a = 0.0;
        level[(size_t) k] = toDb (a);
        loudestLevel = std::max (loudestLevel, level[(size_t) k]);
        instant[(size_t) k] = p;
        loudestPower = std::max (loudestPower, p);
    }
    stepNow = std::max (-240.0f, toDb (loudestPower));

    // The partials' spacing: SHIV's harmonic spacing, or the sound's lowest strong partial when that is closer (a chord's
    // partials are never further apart than its lowest note); the maxima are the loudest within fillShare x it
    readSpacing();
    readPartials (loudestLevel);
    float space = 0.0f;
    if (spacingHz > 0.0f)
        space = spacingHz;
    if (lowestPartialHz > 0.0f)
        space = space > 0.0f ? std::min (space, lowestPartialHz) : lowestPartialHz;
    partialSpacingHz = space;
    fillBins = space > 0.0f ? std::clamp ((int) std::lround (fillShare * space / binHz), 1, maxFillBins) : defaultFillBins;
    peakEnvelope();
}

// The envelope on the log axis, what stands out of it, the peaks read as bells; false between notes (nothing read)
bool ResonanceEar::readShape (float lowOctave, float highOctave, float depth, float thresholdDb, int openHalf, float qMin, float qMax) noexcept
{
    const float now = stepNow;
    const int maxima = readMoves();

    float loudest = -200.0f;
    for (int j = 0; j < points; ++j)
    {
        float v;
        const int a = pointFrom[(size_t) j], b = pointTo[(size_t) j];
        if (b > a)
        {
            v = upper[(size_t) a];
            int top = a;
            for (int k = a + 1; k < b; ++k)
                if (upper[(size_t) k] > v)
                {
                    v = upper[(size_t) k];
                    top = k;
                }
            pointTop[(size_t) j] = top;
        }
        else
        {
            const float x = pointBin[(size_t) j];
            const int k = (int) x;
            const float t = x - (float) k;
            v = upper[(size_t) k] + t * (upper[(size_t) k + 1] - upper[(size_t) k]);
            pointTop[(size_t) j] = t < 0.5f ? k : k + 1;
        }
        envelope[(size_t) j] = v;
        loudest = std::max (loudest, v);
    }

    // Between notes (SHIV's gaps): nothing is read, the bells hold where they are
    recentLoudest = std::max (now, recentLoudest - gapFallDb);
    const bool wasGap = inGap;
    inGap = now < std::max (floorDb, recentLoudest - gapDb);
    if (inGap)
    {
        peakCount = 0;
        return false;
    }
    if (wasGap)
        wordStart = hopCount;
    updateTonality (maxima);
    for (int j = 0; j < points; ++j)
        jitterGrid[(size_t) j] = jitter[(size_t) pointTop[(size_t) j]];

    morph<false> (envelope.data(), eroded.data(), 0, points, openHalf, forward.data(), backward.data());
    morph<true> (eroded.data(), base.data(), 0, points, openHalf, forward.data(), backward.data());
    for (int j = 0; j < points; ++j)
        excess[(size_t) j] = std::max (0.0f, envelope[(size_t) j] - base[(size_t) j]);

    // EVICT's: a partial standing above the line between its neighbours on the envelope. A lone low harmonic's neighbours
    // lie further than the opening's element on the log axis, which then reads only part of how far it stands out
    std::fill (vertexExcess.begin() + kFrom, vertexExcess.begin() + kTo, 0.0f);
    for (int i = 1; i + 1 < hullCount; ++i)
    {
        const int a = hull[(size_t) i - 1], k = hull[(size_t) i], b = hull[(size_t) i + 1];
        if (b - a > bridgeBins)
            continue;
        const float line = level[(size_t) a] + (level[(size_t) b] - level[(size_t) a]) * (float) (k - a) / (float) (b - a);
        vertexExcess[(size_t) k] = std::max (0.0f, level[(size_t) k] - line);
    }
    for (int j = 0; j < points; ++j)
        excess[(size_t) j] = std::max (excess[(size_t) j], vertexExcess[(size_t) pointTop[(size_t) j]]);

    findPeaks (loudest, lowOctave, highOctave, depth, thresholdDb, openHalf, qMin, qMax);
    updateContexts (thresholdDb);
    return true;
}

// EVICT's memory of resonances (Resonance.h, "a context"): what stood out in this analysis, added to the context; and when
// the notes have changed, the context closed and the memory moved
void ResonanceEar::updateContexts (float thresholdDb) noexcept
{
    const float bottom = std::log2 (cfg.gridLowHz), lowest = thresholdDb - 0.5f * kneeDb;
    const int nearPoints = (int) std::lround (notesNear * perOctave);
    std::fill (standNow.begin(), standNow.end(), 0.0f);
    for (int p = 0; p < peakCount; ++p)
    {
        const auto& peak = peaks[(size_t) p];
        const float stands = smooth ((peak.excessDb - (lowest - memoryRelaxDb + onePartialDb * peak.sparse)) / kneeDb);
        if (peak.guarded || stands <= 0.0f)
            continue;
        // The partial beneath it: the nearest to its centre, within notesNear
        float beneathHz = 0.0f, closest = notesNear;
        for (int i = 0; i < partialCount; ++i)
            if (const float d = std::abs (std::log2 (partialHz[(size_t) i]) - peak.octave); d < closest)
            {
                closest = d;
                beneathHz = partialHz[(size_t) i];
            }
        const int j0 = (int) std::lround ((peak.octave - bottom) * perOctave);
        for (int j = std::max (0, j0 - nearPoints); j <= std::min (points - 1, j0 + nearPoints); ++j)
            if (stands > standNow[(size_t) j])
            {
                standNow[(size_t) j] = stands;
                partialNow[(size_t) j] = beneathHz;
            }
    }
    for (int j = 0; j < points; ++j)
    {
        contextSum[(size_t) j] += standNow[(size_t) j];
        if (standNow[(size_t) j] >= 0.5f)
            contextPartial[(size_t) j] = partialNow[(size_t) j];
    }
    ++contextCount;
    if (! contextSnapped && contextCount >= settleHops)
    {
        snapshot (contextSnapshot.data());
        contextSnapped = true;
    }
    if (! ownContexts || ! contextSnapped || contextCount < contextHops)
        return;
    const float stayed = partialsStayed (contextSnapshot.data(), 0.0f, 0.0f, false);   // all the partials
    if (stayed < 0.0f || stayed >= notesMoved)
        return;
    closeContext();
    closedContext = true;
}

// The notes changed: the context closes, and the memory moves
void ResonanceEar::closeContext() noexcept
{
    if (contextCount == 0)
        return;
    ++contexts;
    const float third = (float) binHz / 3.0f;
    for (int j = 0; j < points; ++j)
    {
        float& r = recurrence[(size_t) j];
        const bool stood = contextSum[(size_t) j] >= standShare * (float) contextCount;
        const float now = contextPartial[(size_t) j], before = lastPartial[(size_t) j];
        if (stood)
        {
            const bool same = lastStood[(size_t) j] != 0 && now > 0.0f && before > 0.0f
                           && std::abs (now - before) <= std::max (third, sameShare * now);
            if (! same)
                r += recurrenceStep * (1.0f - r);
        }
        else
            r -= recurrenceStep * r;
        lastStood[(size_t) j] = stood ? 1 : 0;
        lastPartial[(size_t) j] = stood ? now : 0.0f;
        contextSum[(size_t) j] = 0.0f;
        contextPartial[(size_t) j] = 0.0f;
    }
    contextCount = 0;
    contextSnapped = false;
}

float ResonanceEar::evidenceAt (float octave) const noexcept
{
    const int j0 = (int) std::lround ((octave - std::log2 (cfg.gridLowHz)) * perOctave);
    float r = 0.0f;
    for (int j = std::max (0, j0 - 2); j <= std::min (points - 1, j0 + 2); ++j)
        r = std::max (r, recurrence[(size_t) j]);
    return smooth ((r - recurrenceFrom) / (recurrenceFull - recurrenceFrom));
}

// EVICT's: the partials (each a bin loudest within two either way, within partialDb of the loudest) and the lowest strong
// one (within lowestDb of the loudest, from lowestPartialFromHz)
void ResonanceEar::readPartials (float loudestDb) noexcept
{
    partialCount = 0;
    lowestPartialHz = 0.0f;
    const float floorLevel = loudestDb - partialDb, strong = loudestDb - lowestDb;
    const int lowestBin = std::max (kFrom + 2, (int) std::ceil (cfg.lowestPartialFromHz / binHz));
    for (int k = std::max (2, kFrom + 2); k < kTo - 2; ++k)
    {
        const float v = level[(size_t) k];
        if (v <= floorLevel || v < level[(size_t) k - 1] || v <= level[(size_t) k + 1] || v < level[(size_t) k - 2]
            || v <= level[(size_t) k + 2])
            continue;
        // Its frequency between bins: the parabola through the top and its neighbours
        const float a = level[(size_t) k - 1], c = level[(size_t) k + 1];
        const float curve = a - 2.0f * v + c;
        const float off = curve < 0.0f ? std::clamp (0.5f * (a - c) / curve, -0.5f, 0.5f) : 0.0f;
        const float hz = (float) (((double) k + off) * binHz);
        partialAt[(size_t) partialCount] = k;
        partialHz[(size_t) partialCount] = hz;
        partialPower[(size_t) partialCount++] = (float) average[(size_t) k];
        if (lowestPartialHz <= 0.0f && k >= lowestBin && v >= strong)
            lowestPartialHz = hz;
    }
}

float ResonanceEar::partialsStayed (const float* snap, float octave, float around, bool beneath) const noexcept
{
    double same = 0.0, total = 0.0;
    const int last = n / 2;
    const float third = (float) binHz / 3.0f;
    for (int i = 0; i < partialCount; ++i)
    {
        const int k = partialAt[(size_t) i];
        const float hz = partialHz[(size_t) i];
        if ((std::abs (std::log2 (hz) - octave) < around) != beneath)
            continue;
        const double p = partialPower[(size_t) i];
        total += p;
        const float tolerance = std::max (third, sameShare * hz);
        for (int j = std::max (0, k - 1); j <= std::min (last, k + 1); ++j)
            if (snap[j] > 0.0f && std::abs (snap[j] - hz) <= tolerance)
            {
                same += p;
                break;
            }
    }
    return total > 0.0 ? (float) (same / total) : -1.0f;
}

void ResonanceEar::snapshot (float* out) const noexcept
{
    std::fill (out, out + bins(), 0.0f);
    for (int i = 0; i < partialCount; ++i)
        out[partialAt[(size_t) i]] = partialHz[(size_t) i];
}

// SHIV's readMoves(): the tonality at the envelope's maxima
int ResonanceEar::readMoves() noexcept
{
    int maxima = 0;
    for (int k = kFrom; k < kTo; ++k)
        if (level[(size_t) k] >= dilated[(size_t) k])
        {
            const float before = toDb (std::max ({ previous[(size_t) std::max (kFrom, k - 1)], previous[(size_t) k],
                                                   previous[(size_t) std::min (kTo - 1, k + 1)] }));
            maximaAt[(size_t) maxima] = k;
            maximaPower[(size_t) maxima] = std::pow (10.0f, 0.1f * std::max (level[(size_t) k], -150.0f));
            maximaMoved[(size_t) maxima++] = std::clamp (toDb (instant[(size_t) k]) - before, -30.0f, 30.0f);
        }
    std::swap (instant, previous);
    for (int i = 0, lo = 0, hi = 0; i < maxima; ++i)
    {
        const int k = maximaAt[(size_t) i];
        while (maximaAt[(size_t) lo] < k - jitterHalf)
            ++lo;
        while (hi < maxima && maximaAt[(size_t) hi] <= k + jitterHalf)
            ++hi;
        double sum = 0.0, weights = 0.0;
        for (int m = lo; m < hi; ++m)
        {
            sum += (double) maximaPower[(size_t) m] * maximaMoved[(size_t) m];
            weights += maximaPower[(size_t) m];
        }
        const float common = (float) (sum / std::max (weights, 1.0e-30));
        const float own = maximaMoved[(size_t) i] - common;
        maximaOwn[(size_t) i] = std::abs (common) > swingDb ? -1.0f : own * own;
    }
    return maxima;
}

// SHIV's updateTonality()
void ResonanceEar::updateTonality (int maxima) noexcept
{
    if (maxima == 0)
        return;
    const float jitterCoef = (float) (1.0 - std::exp (-(double) hop / (jitterMs * 0.001 * sr)));
    const int bridge = std::max (bridgeMinBins, (int) std::lround (bridgeShare * (float) fillBins));
    for (int i = 0; i <= maxima; ++i)
    {
        const int from = i == 0 ? kFrom : maximaAt[(size_t) i - 1];
        const int to = i == maxima ? kTo : maximaAt[(size_t) i];
        const float a = maximaOwn[(size_t) std::max (0, i - 1)], b = maximaOwn[(size_t) std::min (maxima - 1, i)];
        const bool join = i > 0 && i < maxima && to - from <= bridge && a >= 0.0f && b >= 0.0f;
        for (int k = from; k < to; ++k)
        {
            const float v = join ? a + (b - a) * (float) (k - from) / (float) (to - from)
                                 : (i == 0 || (i < maxima && to - k < k - from) ? b : a);
            if (v >= 0.0f)
                jitter[(size_t) k] += jitterCoef * (v - jitter[(size_t) k]);
            else
                jitter[(size_t) k] = std::max (jitter[(size_t) k], noisyJitter);
        }
    }
}

// The peak envelope, EVICT's (SHIV's joins the maxima within 0.6 x one voice's harmonic spacing): every top (the loudest
// within two bins either way), joined by straight lines across gaps up to bridgeShare x the partials' spacing, a top
// lying hullDropDb or more under both its neighbours (within the bridge) passed over, twice round. A chord's partials are
// uneven (each note's own fall, detuned voices beating), and a weak one in a gap between strong ones, or the floor between
// two partials, would pull the envelope down there and make its neighbours stand out by the whole dip
void ResonanceEar::peakEnvelope() noexcept
{
    // The tonality's maxima, as SHIV's (readMoves)
    morph<true> (level.data(), dilated.data(), kFrom, kTo, fillBins, forward.data(), backward.data());
    // The envelope's: every top (the loudest within two bins either way), the weak ones then passed over, joined across
    // gaps up to bridgeShare x the partials' spacing (at least bridgeMinHz)
    const int bridge = std::max (bridgeMinBins, partialSpacingHz > 0.0f ? (int) std::lround (bridgeShare * partialSpacingHz / binHz)
                                                                       : (int) std::lround (bridgeShare * (float) defaultFillBins));
    int count = 0;
    for (int k = kFrom + 2; k < kTo - 2; ++k)
    {
        const float v = level[(size_t) k];
        if (v >= level[(size_t) k - 1] && v > level[(size_t) k + 1] && v >= level[(size_t) k - 2] && v > level[(size_t) k + 2])
            hull[(size_t) count++] = k;
    }
    for (int pass = 0; pass < 2; ++pass)
    {
        int kept = 0;
        for (int i = 0; i < count; ++i)
        {
            const int k = hull[(size_t) i];
            if (kept > 0 && i + 1 < count)
            {
                const int a = hull[(size_t) kept - 1], b = hull[(size_t) i + 1];
                if (b - a <= bridge && level[(size_t) k] < std::min (level[(size_t) a], level[(size_t) b]) - hullDropDb)
                    continue;
            }
            hull[(size_t) kept++] = k;
        }
        count = kept;
    }
    hullCount = count;
    bridgeBins = bridge;
    for (int k = kFrom; k < kTo; ++k)
        upper[(size_t) k] = level[(size_t) k];
    for (int i = 0; i < count; ++i)
    {
        const int k = hull[(size_t) i];
        if (i > 0 && k - hull[(size_t) i - 1] <= bridge)
        {
            const int last = hull[(size_t) i - 1];
            const float from = level[(size_t) last], slope = (level[(size_t) k] - from) / (float) (k - last);
            for (int j = last + 1; j < k; ++j)
                upper[(size_t) j] = std::max (level[(size_t) j], from + slope * (float) (j - last));
        }
    }
}

// SHIV's readSpacing(), without setting the fill (analyse() picks it)
void ResonanceEar::readSpacing() noexcept
{
    spacingHz = 0.0f;
    if (sTo <= sFrom)
        return;
    runningSum[(size_t) kFrom] = 0.0;
    for (int k = kFrom; k < kTo; ++k)
        runningSum[(size_t) k + 1] = runningSum[(size_t) k] + level[(size_t) k];
    const int last = sTo + lagTo + 1;
    for (int k = sFrom; k <= last; ++k)
    {
        const int a = k - rippleHalf, b = k + rippleHalf + 1;
        ripple[(size_t) k] = level[(size_t) k] - (runningSum[(size_t) b] - runningSum[(size_t) a]) / (double) (b - a);
    }
    double energy = 0.0;
    for (int k = sFrom; k < sTo; ++k)
        energy += ripple[(size_t) k] * ripple[(size_t) k];
    if (energy < 1.0e-6)
        return;
    const auto correlate = [this, energy] (int lag)
    {
        double sum = 0.0;
        for (int k = sFrom; k < sTo; ++k)
            sum += ripple[(size_t) k] * ripple[(size_t) (k + lag)];
        correlation[(size_t) lag] = sum / energy;
    };
    correlate (lagFrom - 1);
    correlate (lagFrom);
    for (int lag = lagFrom; lag <= lagTo; ++lag)
    {
        correlate (lag + 1);
        const double c = correlation[(size_t) lag], before = correlation[(size_t) lag - 1], after = correlation[(size_t) lag + 1];
        if (c > voicedCorrelation && c > before && c >= after)
        {
            const double curve = before - 2.0 * c + after;
            const double offset = curve < 0.0 ? std::clamp (0.5 * (before - after) / curve, -0.5, 0.5) : 0.0;
            spacingHz = (float) (((double) lag + offset) * binHz);
            return;
        }
    }
}

// SHIV's findPeaks(), with EVICT's one-partial measure (on the partials' spacing, at any pitch) and the guard
void ResonanceEar::findPeaks (float loudest, float lowOctave, float highOctave, float depth, float thresholdDb, int openHalf,
                              float qMin, float qMax) noexcept
{
    peakCount = 0;
    if (depth <= 0.0f || highOctave <= lowOctave)
        return;
    const float gate = std::max (floorDb, loudest - gateDb);
    const float lowest = thresholdDb - 0.5f * kneeDb - relaxDb;
    const float bottom = std::log2 (cfg.gridLowHz);

    const int jFrom = std::max (1, (int) std::ceil ((lowOctave - bottom) * perOctave));
    const int jTo = std::min (points - 1, (int) std::floor ((highOctave - bottom) * perOctave) + 1);
    int count = 0;
    for (int j = jFrom; j < jTo; ++j)
    {
        const float e = excess[(size_t) j];
        if (e > std::max (minExcessDb, lowest) && e >= excess[(size_t) j - 1] && e > excess[(size_t) j + 1]
            && envelope[(size_t) j] > gate)
            candidates[(size_t) count++] = j;
    }
    std::sort (candidates.begin(), candidates.begin() + count,
               [this] (int a, int b) { return excess[(size_t) a] > excess[(size_t) b]; });
    std::fill (taken.begin(), taken.end(), (unsigned char) 0);

    const bool resolved = partialSpacingHz >= 2.5f * (float) binHz;
    const float lowestOctave = lowestPartialHz > 0.0f ? std::log2 (lowestPartialHz) : -100.0f;
    for (int c = 0; c < count && peakCount < maxPeaks; ++c)
    {
        const int j = candidates[(size_t) c];
        if (taken[(size_t) j])
            continue;
        const float e = excess[(size_t) j], half = e - std::min (0.5f * e, widthDropDb);
        int a = j;
        while (a > 0 && ! taken[(size_t) a - 1] && excess[(size_t) a - 1] > half)
            --a;
        float left = (float) a;
        if (a > 0 && ! taken[(size_t) a - 1])
        {
            const float lo = excess[(size_t) a - 1], hi = excess[(size_t) a];
            left = (float) a - (hi > lo ? (hi - half) / (hi - lo) : 0.0f);
        }
        int b = j;
        while (b < points - 1 && ! taken[(size_t) b + 1] && excess[(size_t) b + 1] > half)
            ++b;
        float right = (float) b;
        if (b < points - 1 && ! taken[(size_t) b + 1])
        {
            const float lo = excess[(size_t) b + 1], hi = excess[(size_t) b];
            right = (float) b + (hi > lo ? (hi - half) / (hi - lo) : 0.0f);
        }
        double jumps = 0.0, weights = 0.0;
        for (int k = a; k <= b; ++k)
        {
            taken[(size_t) k] = 1;
            const double w = std::pow (10.0, 0.1 * (double) (envelope[(size_t) k] - envelope[(size_t) j]));
            jumps += w * jitterGrid[(size_t) k];
            weights += w;
        }
        const float tonal = std::clamp ((noisyJitter - (float) (jumps / weights)) / (noisyJitter - steadyJitter), 0.0f, 1.0f);

        const float centre = bottom + 0.5f * (left + right) / perOctave;
        if (centre < lowOctave || centre > highOctave)
            continue;
        const float hz = std::exp2 (centre), octaves = (right - left) / perOctave;
        const float wide = hz * (std::exp2 (0.5f * octaves) - std::exp2 (-0.5f * octaves));
        const float narrowed = std::max (0.6f * wide, wide - smearBins * (float) binHz);
        const float measured = 2.0f * std::asinh (0.5f * narrowed / hz) / std::log (2.0f);
        const float read = std::min (e, maxReadDb);
        const auto [bellGain, width] = asBell (read, measured, read - (e - half), (float) openHalf / perOctave);
        const float broad = std::clamp ((width - broadShare * qMin) / (broadShare * qMin), 0.0f, 1.0f);
        const float gain = std::min (bellGain, maxLift * read) * broad;

        // EVICT's: a peak resting on one partial (narrower than two of the partials' spacings) must stand out further,
        // at any pitch; over partials too close to resolve it is a bump on a continuum, as a resonance's is
        const float sparse = resolved ? std::clamp (2.0f - wide / std::max (partialSpacingHz, 1.0f), 0.0f, 1.0f) : 0.0f;
        const bool guarded = std::abs (centre - lowestOctave) < guardOctaves || std::abs (centre - lowestOctave - 1.0f) < guardOctaves;
        peaks[(size_t) peakCount++] = { centre, std::log2 (std::clamp (width, qMin, qMax)), gain, e, sparse, tonal, guarded };
    }
}

float ResonanceEar::gridAt (const std::vector<float>& values, float hz) const noexcept
{
    if (points < 2 || values.empty())
        return 0.0f;
    const float x = std::clamp (std::log2 (std::max (hz, 1.0f) / cfg.gridLowHz) * perOctave, 0.0f, (float) (points - 1));
    const int j = std::min ((int) x, points - 2);
    const float t = x - (float) j;
    return values[(size_t) j] + t * (values[(size_t) j + 1] - values[(size_t) j]);
}

//==============================================================================
void Resonance::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 && std::isfinite (sampleRate) ? sampleRate : 48000.0;
    ResonanceEar::Config highCfg;                 // SHIV's ear, its bins averaged over 40 ms (SHIV's 15)
    highCfg.averageMs = 40.0f;
    high.prepare (highCfg, sr);

    // The low ear: 1024 points at 11 to 12 kHz (85 to 93 ms, bins of 11 to 12 Hz), from 30 Hz to 2 kHz
    decimate = sr <= 50000.0 ? 4 : sr <= 100000.0 ? 8 : 16;
    ResonanceEar::Config lowCfg;
    lowCfg.fixedSize = 1024;
    lowCfg.averageMs = 60.0f;
    lowCfg.gridLowHz = 30.0f;
    lowCfg.gridHighHz = 3000.0f;
    lowCfg.defaultFillHz = 25.0f;
    lowCfg.maxFillHz = 240.0f;
    lowCfg.bridgeMinHz = 150.0f;
    lowCfg.lowestSpacingHz = 30.0f;
    lowCfg.highestSpacingHz = 400.0f;
    lowCfg.spacingFromHz = 60.0f;
    lowCfg.spacingToHz = 1500.0f;
    lowCfg.rippleHalfHz = 190.0f;
    lowCfg.jitterHalfHz = 100.0f;
    lowCfg.lowestPartialFromHz = 30.0f;
    const double lowRate = sr / decimate;
    low.prepare (lowCfg, lowRate);
    for (size_t k = 0; k < lowpass.size(); ++k)
        lowpass[k] = filters::lowpass (0.375 * lowRate, butterworth8[k], sr);

    snapStride = std::max (high.bins(), low.bins());
    snapshots.assign ((size_t) resonance::maxCuts * (size_t) snapStride, 0.0f);

    for (int e = 0; e < 2; ++e)
    {
        const auto& ear = e == 0 ? high : low;
        const double hopRate = ear.sr / ear.hop;   // analyses per second
        const auto perHop = [hopRate] (float ms) { return (float) (1.0 - std::exp (-1000.0 / (ms * hopRate))); };
        const auto hops = [hopRate] (float ms) { return std::max (1, (int) std::lround (ms * 0.001 * hopRate)); };
        auto& t = timing[e];
        t.persistFall = perHop (persistFallMs);
        t.typicalCoef = perHop (typicalMs);
        t.velocityCoef = perHop (velocityMs);
        t.faintHops = hops (faintHoldMs);
        t.forgetHops = hops (forgetMs);
        t.onsetHops = hops (onsetMs);
        t.eventHops = hops (eventMs);
        t.heldHops = hops (heldMs);
    }
    quickCoef = perTick (quickReleaseMs, sr, controlEvery);
    glideCoef = perTick (glideMs, sr, controlEvery);
    qGlideCoef = perTick (qGlideMs, sr, controlEvery);
    fade.prepare (sr);
    deltaFade.prepare (sr);
    mixGlide.prepare (sr, dyn::fadeMs);
    reset();
}

void Resonance::clearRun() noexcept
{
    high.clear();
    low.clear();
    for (auto& s : slots)
        s = Slot {};
    std::fill (snapshots.begin(), snapshots.end(), 0.0f);
    for (auto& section : lowpassState)
        for (auto& ch : section)
            ch.clear();
    decimateCount = 0;
    controlCountdown = 0;
    stepCountdown = 0;
}

void Resonance::reset() noexcept
{
    clearRun();
    fade.restart();
    deltaFade.restart();
    mixGlide.restart();
}

void Resonance::setUp (const ResonanceParams& p) noexcept
{
    if (fade.set (p.on))
        clearRun();
    deltaFade.set (p.delta);
    mixGlide.set (std::clamp (std::isfinite (p.mix) ? p.mix : 1.0f, 0.0f, 1.0f));

    const auto unit = [] (float v, float fallback) { return std::isfinite (v) ? std::clamp (v, 0.0f, 1.0f) : fallback; };
    depth = unit (p.depth, 0.0f);
    const float sharp = unit (p.sharpness, 0.5f);
    openHalf = std::max (2, (int) std::lround (0.5 * perOctave * std::pow (4.0, -sharp)));
    qMin = 1.5f * std::pow (4.0f, sharp);
    qMax = 20.0f;
    thresholdDb = 2.0f + 5.0f * unit (p.selectivity, 0.5f);
    margins = marginsFor (unit (p.proof, 0.5f));
    high.memoryRelaxDb = low.memoryRelaxDb = margins.memoryRelaxDb;

    const float top = (float) std::min ((double) maxResHighHz, 0.45 * sr);
    const float lowHz = std::clamp (std::isfinite (p.lowHz) ? p.lowHz : 100.0f, minResLowHz, std::min (maxResLowHz, top / 1.26f));
    const float highHz = std::clamp (std::isfinite (p.highHz) ? p.highHz : 12000.0f, std::max (minResHighHz, lowHz * 1.26f), top);
    lowOctave = std::log2 (lowHz);
    highOctave = std::log2 (highHz);

    // An ear starts empty when it comes on; its bells let go when it goes off
    const bool wantLow = lowHz < splitHz, wantHigh = highHz > splitHz;
    for (int e = 0; e < 2; ++e)
    {
        bool& on = e == 0 ? highOn : lowOn;
        const bool want = e == 0 ? wantHigh : wantLow;
        if (want == on)
            continue;
        if (want)
        {
            (e == 0 ? high : low).clear();
            if (e == 1)
            {
                for (auto& section : lowpassState)
                    for (auto& ch : section)
                        ch.clear();
                decimateCount = 0;
            }
        }
        else
            for (auto& s : slots)
                if (s.ear == e && s.active)
                {
                    s.active = false;
                    s.targetDb = 0.0f;
                }
        on = want;
    }
    high.ownContexts = ! lowOn;

    const auto ms = [] (float v, float lo, float hi, float fallback) { return std::isfinite (v) ? std::clamp (v, lo, hi) : fallback; };
    attackMs = ms (p.attackMs, minResAttackMs, maxResAttackMs, 5.0f);
    releaseMs = ms (p.releaseMs, minResReleaseMs, maxResReleaseMs, 80.0f);
    attackCoef = perTick (attackMs, sr, controlEvery);
    releaseCoef = perTick (releaseMs, sr, controlEvery);
}

void Resonance::process (float& left, float& right) noexcept
{
    const float f = fade.next();
    deltaFade.next();
    const float m = mixGlide.next();
    if (fade.stopped())
        return;

    const float inL = sane (left), inR = sane (right);
    const float split = std::log2 (splitHz);
    const auto runOut = [&] (int which)   // a new analysis due before the last is done (never at these hops): done now
    {
        auto& e = which == 0 ? high : low;
        while (e.busy())
            if (which == 0 ? e.step (std::max (lowOctave, split), highOctave, depth, thresholdDb, openHalf, qMin, qMax)
                           : e.step (lowOctave, std::min (highOctave, split), depth, thresholdDb, openHalf, qMin, qMax))
                finish (which);
    };
    if (highOn && high.push (inL, inR))
    {
        runOut (0);
        high.begin();
    }
    if (lowOn)
    {
        float yl = inL, yr = inR;
        for (size_t k = 0; k < lowpass.size(); ++k)
        {
            yl = filters::tick (lowpass[k], lowpassState[k][0], yl);
            yr = filters::tick (lowpass[k], lowpassState[k][1], yr);
        }
        if (++decimateCount >= decimate)
        {
            decimateCount = 0;
            if (low.push (yl, yr))
            {
                runOut (1);
                low.begin();
            }
        }
    }
    // One piece of an analysis every stepEvery samples, the high ear's first: a callback of 16 samples carries at most one
    if (--stepCountdown <= 0)
    {
        stepCountdown = stepEvery;
        if (highOn && high.busy())
        {
            if (high.step (std::max (lowOctave, split), highOctave, depth, thresholdDb, openHalf, qMin, qMax))
                finish (0);
        }
        else if (lowOn && low.busy())
        {
            if (low.step (lowOctave, std::min (highOctave, split), depth, thresholdDb, openHalf, qMin, qMax))
                finish (1);
        }
    }
    if (--controlCountdown <= 0)
    {
        controlCountdown = controlEvery;
        control();
    }

    float l = inL, r = inR;
    for (auto& s : slots)
        if (s.onPath)
        {
            if (s.ramp > 0)
            {
                --s.ramp;
                s.c.a1 += s.stepA1;
                s.c.a2 += s.stepA2;
                s.c.a3 += s.stepA3;
                s.c.m1 += s.stepM1;
            }
            l = filters::tick (s.c, s.state[0], l);
            r = filters::tick (s.c, s.state[1], r);
        }
    if (m < 1.0f)
    {
        l = inL + m * (l - inL);
        r = inR + m * (r - inR);
    }
    if (fade.full())
    {
        left = l;
        right = r;
    }
    else
    {
        left = inL + f * (l - inL);
        right = inR + f * (r - inR);
    }
    if (! std::isfinite (left + right))
    {
        clearRun();
        left = right = 0.0f;
    }
}

// SHIV's assign(), for one ear's peaks and bells, with EVICT's evidence (Resonance.h: held notes, changes of notes)
void Resonance::assign (int which) noexcept
{
    auto& e = which == 0 ? high : low;
    const auto& t = timing[which];
    if (e.inGap)
        return;   // every bell holds: its cut, its place, its evidence
    const float lowest = thresholdDb - 0.5f * kneeDb;
    const long long now = e.hopCount;

    std::array<bool, maxCuts> used {}, clear {};
    for (int p = 0; p < e.peakCount; ++p)
    {
        const auto& peak = e.peaks[(size_t) p];
        int best = -1;
        float nearest = matchOctaves;
        for (int s = 0; s < maxCuts; ++s)
        {
            const auto& slot = slots[(size_t) s];
            if (used[(size_t) s] || ! slot.active || slot.ear != which)
                continue;
            if (const float dist = std::abs (slot.octave - peak.octave); dist < nearest)
            {
                nearest = dist;
                best = s;
            }
        }

        const bool one = peak.sparse > 0.5f;
        const float strictFrom = lowest + onePartialDb * peak.sparse;
        const float stands = smooth ((peak.excessDb - strictFrom) / kneeDb);
        const float sure = best >= 0 ? slots[(size_t) best].evidence : 0.0f;
        const float fullDb = std::min (maxCutDb, depth * peak.gainDb * smooth ((peak.excessDb - (strictFrom - sure * relaxDb)) / kneeDb));

        bool clearly = false;
        if (best >= 0)
        {
            const auto& slot = slots[(size_t) best];
            clearly = stands >= 0.5f;
            const bool faint = nearest <= faintOctaves && peak.excessDb >= faintShare * slot.typicalExcessDb;
            if (! clearly && ! faint)
                best = -1;
        }
        if (best < 0)
        {
            if (stands < 0.5f || fullDb <= idleDb || peak.guarded)
                continue;
            // A free bell (while this ear has fewer than maxPerEar), or the least sure of its own that saw nothing this
            // time and is not cutting
            int own = 0;
            for (const auto& slot : slots)
                own += slot.active && slot.ear == which ? 1 : 0;
            for (int s = 0; s < maxCuts; ++s)
            {
                const auto& slot = slots[(size_t) s];
                if (used[(size_t) s] || slot.onPath)
                    continue;
                if (! slot.active)
                {
                    if (own < maxPerEar)
                    {
                        best = s;
                        break;
                    }
                    continue;
                }
                if (slot.ear != which)
                    continue;
                if (best < 0 || slot.evidence < slots[(size_t) best].evidence
                    || (slot.evidence == slots[(size_t) best].evidence && slot.unseen > slots[(size_t) best].unseen))
                    best = s;
            }
            if (best < 0)
                continue;
            auto& slot = slots[(size_t) best];
            slot = Slot {};
            slot.active = true;
            slot.ear = which;
            slot.octave = slot.targetOctave = slot.anchor = peak.octave;
            slot.logQ = slot.targetLogQ = peak.logQ;
            slot.snapshotAt = slot.stillSince = now;
            e.snapshot (snapshotOf (best));
            clearly = true;
        }
        used[(size_t) best] = true;
        auto& slot = slots[(size_t) best];
        slot.unseen = 0;
        slot.guarded = peak.guarded;
        slot.sparse = peak.sparse;
        slot.excessDb = peak.excessDb;
        if (clearly)
        {
            clear[(size_t) best] = true;
            // Near: within stayOctaves, or half the partials' spacing (a resonance between partials lifts the nearest
            // one, so its reading moves by up to that), plus the bell's own glide (SHIV's)
            const float spacing = e.partialSpacingHz;
            const float harmonic = spacing > 0.0f ? spacingStay * spacing / std::exp2 (peak.octave) / 0.6931f : 0.0f;
            const float near = std::max (stayOctaves, std::min (harmonic, notesNear));
            const float step = peak.octave - slot.targetOctave;
            if (slot.lastClearAt == now - 1 && std::abs (step) <= near)
                slot.velocity += t.velocityCoef * (step - slot.velocity);
            const float glide = std::min (std::abs (slot.velocity), driftPerSecond * e.hopSeconds);
            if (slot.lastClearAt >= 0 && std::abs (step) > near + glide * (float) (now - slot.lastClearAt))
                slot.jumped = true;
            slot.lastClearAt = now;
            float* snap = snapshotOf (best);
            const auto restart = [&]
            {
                e.snapshot (snap);
                slot.anchor = peak.octave;
                slot.snapshotAt = slot.stillSince = now;
                slot.jumped = false;
            };
            const float away = std::abs (peak.octave - slot.anchor);
            const bool stayed = ! slot.jumped && away <= std::min (maxDriftOctaves, near + glide * (float) (now - slot.snapshotAt));
            const float outside = e.partialsStayed (snap, peak.octave, notesAround, false);
            if (slot.jumped)
                restart();
            else if (! one && away >= glideOctaves && (outside < 0.0f || outside >= glideHold)
                     && std::abs (slot.velocity) >= minGlidePerSecond * e.hopSeconds
                     && (slot.velocity > 0.0f) == (peak.octave > slot.anchor))
            {
                // A bump gliding on its own while the partials hold: a resonant filter's sweep (SHIV's glide rule; one
                // partial gliding on its own is one note bending, not a resonance)
                slot.own = std::min (1.0f, slot.own + evidenceStep);
                slot.raisedAt = now;
                slot.lastRule = Rule::glide;
                slot.ownFrom = Rule::glide;
                restart();
            }
            else if (! stayed || (outside >= 0.0f && outside < notesMoved))
                restart();   // drifted off where it was, or the notes changed under it: watched again from here
            else if (now - slot.stillSince >= t.heldHops)
            {
                // Held: it has stood out and stayed put for heldMs (soothe's way), up to how far it stands out beyond
                // what the held rule asks: a bump heldBumpDb over SELECTIVITY's threshold, one partial heldOneDb (and at
                // most heldOneCap: an instrument's own partials stand out of their neighbours as far as a resonance does)
                const float over = peak.excessDb - thresholdDb - (one ? margins.heldOneDb : margins.heldBumpDb);
                const float cap = (one ? margins.heldOneCap : 1.0f) * smooth (over / kneeDb + 0.5f);
                if (slot.own < cap)
                {
                    slot.own = std::min (cap, slot.own + evidenceStep);
                    slot.raisedAt = now;
                    slot.lastRule = slot.ownFrom = Rule::held;
                }
                else if (slot.ownFrom == Rule::held)
                    slot.own = std::max (cap, slot.own - evidenceStep);   // above what the held rule allows now (PROOF raised,
                                                                          // or it stands out less): down as it came up
                slot.stillSince = now;
            }
            // The memory's: this frequency has stood out over changes of notes with other partials beneath it
            const float remembered = e.evidenceAt (peak.octave);
            if (remembered > slot.own)
                slot.lastRule = Rule::notes;
            slot.evidence = peak.guarded ? 0.0f : std::max (slot.own, remembered);   // never the lowest strong partial

            const float cutDb = fullDb * slot.evidence;
            slot.targetOctave = peak.octave;
            slot.targetLogQ = peak.logQ;
            slot.typicalDb += (cutDb - slot.typicalDb) * t.typicalCoef;
            slot.typicalExcessDb += (peak.excessDb - slot.typicalExcessDb) * t.typicalCoef;
            slot.targetDb = cutDb;
        }
        else
        {
            // Seen faintly (between two partials of this note, or beside a stronger one): it keeps a share of its usual cut
            slot.evidence = slot.guarded ? 0.0f : std::max (slot.own, e.evidenceAt (slot.octave));
            slot.targetDb = std::max (fullDb * slot.evidence, slot.evidence * slot.typicalDb
                                                              * std::max (0.0f, 1.0f - (float) slot.unclear / (float) t.faintHops));
        }
    }
    for (int s = 0; s < maxCuts; ++s)
    {
        auto& slot = slots[(size_t) s];
        if (! slot.active || slot.ear != which)
            continue;
        slot.unclear = clear[(size_t) s] ? 0 : slot.unclear + 1;
        if (! clear[(size_t) s])
            slot.own -= slot.own * t.persistFall;
        slot.quick = ! used[(size_t) s] && now - e.wordStart <= t.onsetHops;
        if (! used[(size_t) s])
        {
            slot.targetDb = 0.0f;
            if (++slot.unseen >= t.forgetHops && ! slot.onPath)
                slot.active = false;
        }
    }
}

void Resonance::finish (int which) noexcept
{
    assign (which);
    if (which == 1 && low.closedContext)
    {
        low.closedContext = false;
        high.closeContext();   // the low ear's changes of notes are the high ear's too
    }
}

// SHIV's control(), with a cut never coming in or letting go faster than one period of its centre
void Resonance::control() noexcept
{
    for (auto& s : slots)
    {
        if (! s.active && ! s.onPath)
            continue;
        const bool rising = s.targetDb > s.cutDb;
        float coef = rising ? attackCoef : s.quick ? quickCoef : releaseCoef;
        const float periodMs = 1000.0f / std::exp2 (s.octave);
        if (periodMs > (rising ? attackMs : s.quick ? quickReleaseMs : releaseMs))
            coef = perTick (periodMs, sr, controlEvery);
        s.cutDb += (s.targetDb - s.cutDb) * coef;
        s.octave += (s.targetOctave - s.octave) * glideCoef;
        s.logQ += (s.targetLogQ - s.logQ) * qGlideCoef;
        if (s.targetDb <= 0.0f && s.cutDb < idleDb)
        {
            s.onPath = false;
            s.cutDb = 0.0f;
            s.ramp = 0;
            continue;
        }
        if (! s.onPath)
        {
            s.onPath = true;
            s.state = {};
            s.c = filters::bell (std::exp2 ((double) s.octave), std::exp2 ((double) s.logQ), 0.0, sr);
            s.madeDb = 0.0f;
            s.madeOctave = s.octave;
            s.madeLogQ = s.logQ;
        }
        if (std::abs (s.cutDb - s.madeDb) > 1.0e-4f || std::abs (s.octave - s.madeOctave) > 1.0e-5f
            || std::abs (s.logQ - s.madeLogQ) > 1.0e-4f)
        {
            s.madeDb = s.cutDb;
            s.madeOctave = s.octave;
            s.madeLogQ = s.logQ;
            const auto c = filters::bell (std::exp2 ((double) s.octave), std::exp2 ((double) s.logQ), -(double) s.cutDb, sr);
            constexpr float share = 1.0f / (float) controlEvery;
            s.stepA1 = (c.a1 - s.c.a1) * share;
            s.stepA2 = (c.a2 - s.c.a2) * share;
            s.stepA3 = (c.a3 - s.c.a3) * share;
            s.stepM1 = (c.m1 - s.c.m1) * share;
            s.c.k = c.k;
            s.ramp = controlEvery;
        }
        else
            s.ramp = 0;
    }
}

Resonance::Cut Resonance::cut (int i) const noexcept
{
    if (i < 0 || i >= maxCuts)
        return {};
    const auto& s = slots[(size_t) i];
    return { std::exp2 (s.octave), std::exp2 (s.logQ), s.onPath ? -s.cutDb : 0.0f };
}

float Resonance::responseDb (float hz) const noexcept
{
    const double phi1 = std::pow (std::sin (filters::pi * std::clamp ((double) hz, 1.0, 0.5 * sr) / sr), 2.0);
    double db = 0.0;
    for (const auto& s : slots)
        if (s.onPath)
            db += 10.0 * std::log10 (std::max (1.0e-30, filters::magnitude2 (filters::fromSvf (s.c), phi1)));
    return (float) db;
}

float Resonance::deepestDb() const noexcept
{
    float deepest = 0.0f;
    for (const auto& s : slots)
        if (s.onPath)
            deepest = std::min (deepest, -s.cutDb);
    return deepest;
}

int Resonance::cutting() const noexcept
{
    int count = 0;
    for (const auto& s : slots)
        count += s.onPath && s.cutDb >= 0.1f ? 1 : 0;
    return count;
}

Resonance::BellState Resonance::bellState (int i) const noexcept
{
    if (i < 0 || i >= maxCuts)
        return {};
    const auto& s = slots[(size_t) i];
    return { s.active, s.ear, std::exp2 (s.octave), s.evidence, s.targetDb, s.lastRule, s.guarded, s.sparse, s.excessDb };
}
}
