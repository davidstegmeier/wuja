#include "companion/dsp/Curve.h"
#include "companion/dsp/Fast.h"

#include <algorithm>
#include <cmath>

namespace xiao::companion
{
namespace
{
    float ramp (float x, float from, float to) noexcept { return std::clamp ((x - from) / (to - from), 0.0f, 1.0f); }

    float unit (float v, float fallback) noexcept { return std::isfinite (v) ? std::clamp (v, 0.0f, 1.0f) : fallback; }

    float perHop (float ms, double sampleRate, int hop) noexcept
    {
        const double hops = (double) ms * 0.001 * sampleRate / hop;
        return hops <= 1.0 ? 1.0f : (float) (1.0 - std::exp (-1.0 / hops));
    }
}

float CutCurve::focusWeight (Focus f, double hz) noexcept
{
    double lo = 0.0, hi = 1.0e9;
    switch (f)
    {
        case Focus::body:     lo = 150.0;  hi = 600.0;   break;
        case Focus::presence: lo = 1000.0; hi = 5000.0;  break;
        case Focus::air:      lo = 6000.0; hi = 16000.0; break;
        case Focus::all:      return 1.0f;
    }
    // A third of an octave either side, a raised cosine down to nothing
    const double outside = hz < lo ? std::log2 (lo / hz) : (hz > hi ? std::log2 (hz / hi) : 0.0);
    const double x = std::min (1.0, outside * 3.0);
    return (float) (0.5 + 0.5 * std::cos (3.14159265358979323846 * x));
}

void CutCurve::prepare (double sampleRate, int hop)
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    hopSize = std::max (1, hop);
    setTuning (tune);
    reset();
}

void CutCurve::setTuning (const CurveTuning& t) noexcept
{
    tune = t;
    for (int away = -spreadDownBands; away <= spreadUpBands; ++away)
    {
        // kernel[j - b + spreadUpBands]: j = b - away lies `away` bands below b
        const float db = away >= 0 ? -tune.spreadUpDb * (float) away : tune.spreadDownDb * (float) away;
        kernel[(size_t) (spreadUpBands - away)] = std::pow (10.0f, db / 10.0f);
    }
    set (settings);
}

void CutCurve::reset() noexcept
{
    cut.fill (0.0f);
    want.fill (0.0f);
    cover.fill (-120.0f);
    track.fill (vocalmap::floorDb);
    vocal.fill (vocalmap::floorDb);
    anyCut = false;
    quietHops = 0;
}

void CutCurve::set (const CurveSettings& s) noexcept
{
    settings = s;
    const float room = unit (s.room, 0.0f);
    const float range = std::isfinite (s.rangeDb) ? std::clamp (s.rangeDb, 1.0f, 24.0f) : 12.0f;
    ceiling = room > 0.0f ? range * std::pow (room, roomExponent) : 0.0f;
    amount = room;
    const float speed = unit (s.speed, 0.5f);
    attack = perHop (tune.attackSlowMs * std::pow (tune.attackFastMs / tune.attackSlowMs, speed), sr, hopSize);
    const float releaseMs = tune.releaseSlowMs * std::pow (tune.releaseFastMs / tune.releaseSlowMs, speed);
    release = perHop (releaseMs, sr, hopSize);
    gapRelease = perHop (std::min (releaseMs, tune.gapReleaseMs), sr, hopSize);
    holdHops = (int) std::lround (tune.gapHoldMs * 0.001 * sr / hopSize);
    const float low = std::isfinite (s.listenLowHz) ? std::clamp (s.listenLowHz, 20.0f, 2000.0f) : 20.0f;
    const float high = std::isfinite (s.listenHighHz) ? std::clamp (s.listenHighHz, 1000.0f, 20000.0f) : 20000.0f;
    for (int b = 0; b < bands; ++b)
    {
        const double hz = BandAnalyser::centreHz (b);
        double w = 1.0;
        if (low > 20.0f)
        {
            const double x = std::pow (hz / low, 16.0);   // a 48 dB per octave Butterworth high-pass's |H|^2
            w *= x / (1.0 + x);
        }
        if (high < 20000.0f)
            w /= 1.0 + std::pow (hz / high, 16.0);
        listen[(size_t) b] = (float) w;
        focusOf[(size_t) b] = focusWeight (s.focus, hz);
    }
}

void CutCurve::update (const std::array<double, bands>& trackPower, const vocalmap::VocalFrame* frame) noexcept
{
    // The track as it listens, and spread over its neighbours
    std::array<float, bands> heard {};
    for (int b = 0; b < bands; ++b)
    {
        const float p = std::isfinite (trackPower[(size_t) b]) ? (float) std::max (0.0, trackPower[(size_t) b]) : 0.0f;
        heard[(size_t) b] = p * listen[(size_t) b];
        track[(size_t) b] = fast::powerDb (heard[(size_t) b]);
    }
    std::array<float, bands> target {};
    const bool sung = frame != nullptr && (float) frame->voiced / 255.0f > tune.voicedFrom;
    quietHops = sung ? 0 : std::min (quietHops + 1, 1 << 20);
    const float fall = tune.gapHoldMs > 0.0f && quietHops > holdHops ? gapRelease : release;
    if (frame != nullptr && ceiling > 0.0f)
    {
        const float voiced = ramp ((float) frame->voiced / 255.0f, tune.voicedFrom, tune.voicedFull);
        std::array<float, bands> raw {};
        for (int b = 0; b < bands; ++b)
            raw[(size_t) b] = vocalmap::decodeDb (frame->bandsDb[b]);
        float loudest = vocalmap::floorDb;
        for (int b = 0; b < bands; ++b)
        {
            const float l = raw[(size_t) std::max (0, b - 1)], m = raw[(size_t) b], h = raw[(size_t) std::min (bands - 1, b + 1)];
            vocal[(size_t) b] = std::max ({ l, m, h });
            loudest = std::max (loudest, m);
        }
        for (int b = 0; b < bands; ++b)
        {
            float spread = 0.0f;
            const int from = std::max (0, b - spreadUpBands), to = std::min (bands - 1, b + spreadDownBands);
            for (int j = from; j <= to; ++j)
                spread += heard[(size_t) j] * kernel[(size_t) (j - b + spreadUpBands)];
            const float v = vocal[(size_t) b];
            cover[(size_t) b] = fast::powerDb (spread) - v;
            const float excess = std::max (0.0f, cover[(size_t) b] - tune.coverFromDb);
            const float active = ramp (v, tune.vocalFloorDb, tune.vocalFloorDb + tune.activeSoftDb)
                               * ramp (v - (loudest - tune.vocalRangeDb), 0.0f, tune.activeSoftDb);
            const float weight = voiced * active * focusOf[(size_t) b];
            float t = weight > 0.0f ? weight * ceiling * std::tanh (tune.share * amount * excess / ceiling) : 0.0f;
            if (tune.payoffDb > 0.0f)
                t *= tune.payoffFloor + (1.0f - tune.payoffFloor) * ramp (excess, ceiling + tune.payoffDb + tune.payoffSoftDb, ceiling + tune.payoffDb);
            target[(size_t) b] = t;
        }
        if (tune.traceBack > 0.0f)
        {
            // Each covered band asks the bands that cover it, in proportion to their share of its cover
            std::array<float, bands> traced {};
            for (int b = 0; b < bands; ++b)
            {
                if (target[(size_t) b] <= 0.0f)
                    continue;
                const int from = std::max (0, b - spreadUpBands), to = std::min (bands - 1, b + spreadDownBands);
                float most = 0.0f;
                for (int j = from; j <= to; ++j)
                    most = std::max (most, heard[(size_t) j] * kernel[(size_t) (j - b + spreadUpBands)]);
                if (most <= 0.0f)
                    continue;
                for (int j = from; j <= to; ++j)
                    traced[(size_t) j] = std::max (traced[(size_t) j], target[(size_t) b] * heard[(size_t) j]
                                                                        * kernel[(size_t) (j - b + spreadUpBands)] / most);
            }
            for (int b = 0; b < bands; ++b)
                target[(size_t) b] += tune.traceBack * (traced[(size_t) b] * focusOf[(size_t) b] - target[(size_t) b]);
        }
        if (tune.dilate > 0)
        {
            const auto t0 = target;
            for (int b = 0; b < bands; ++b)
                for (int d = -tune.dilate; d <= tune.dilate; ++d)
                    if (const int j = b + d; j >= 0 && j < bands)
                        target[(size_t) b] = std::max (target[(size_t) b], t0[(size_t) j] * focusOf[(size_t) b]);
        }
    }
    else
    {
        cover.fill (-120.0f);
        vocal.fill (vocalmap::floorDb);
    }

    // Smooth in frequency: a binomial over 2 smoothHalf + 1 bands ([1 4 6 4 1] / 16 for 2), renormalised at the ends
    std::array<float, 9> binomial {};
    const int half = std::clamp (tune.smoothHalf, 0, 4);
    binomial[0] = 1.0f;
    for (int k = 1; k <= 2 * half; ++k)
        binomial[(size_t) k] = binomial[(size_t) k - 1] * (float) (2 * half - k + 1) / (float) k;
    anyCut = false;
    for (int b = 0; b < bands; ++b)
    {
        float sum = 0.0f, weights = 0.0f;
        for (int d = -half; d <= half; ++d)
            if (const int j = b + d; j >= 0 && j < bands)
            {
                sum += binomial[(size_t) (d + half)] * target[(size_t) j];
                weights += binomial[(size_t) (d + half)];
            }
        want[(size_t) b] = sum / weights;
        // Smooth in time; nothing wanted and under idleDb: nothing at all
        float& c = cut[(size_t) b];
        const float w = want[(size_t) b];
        c += (w - c) * (w > c ? attack : fall);
        if (w <= 0.0f && c < idleDb)
            c = 0.0f;
        anyCut = anyCut || c > 0.0f;
    }
}

float CutCurve::deepestDb() const noexcept
{
    float deepest = 0.0f;
    for (const float c : cut)
        deepest = std::max (deepest, c);
    return deepest;
}
}
