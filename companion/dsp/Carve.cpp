#include "companion/dsp/Carve.h"
#include "companion/dsp/Fast.h"

#include <algorithm>
#include <cmath>

namespace xiao::companion
{
int Carve::latencyFor (Mode m, double sampleRate) noexcept
{
    return m == Mode::linear ? LinearCarve::sizeFor (sampleRate) : 0;
}

void Carve::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    hopSize = vocalmap::hopFor (sr);
    trackMid.prepare (sr);
    trackSide.prepare (sr);
    trackMid.setVoicing (false);
    trackSide.setVoicing (false);
    lag = trackMid.lagSamples();
    lin.prepare (sr);
    zl.prepare (sr);
    cut.prepare (sr, hopSize);
    // The curve for an STFT frame is made for its centre, latency / 2 before its end; the track's reading of a hop is
    // centred lag before the hop's end: so the frame takes the curve of the hop that ended (latency / 2 - lag) earlier
    lineDelay = std::clamp ((int) std::lround ((0.5 * lin.latency() - lag) / hopSize), 0, history - 2);
    behindSamples = { (std::int64_t) lin.latency(), (std::int64_t) std::lround (0.001 * behindMs[0] * sr),
                      (std::int64_t) std::lround (0.001 * behindMs[1] * sr) };
    hopMid.assign ((size_t) hopSize, 0.0f);
    hopSide.assign ((size_t) hopSize, 0.0f);
    for (auto* r : { &mode, &delta, &bypass, &midOnly })
        r->prepare (sr, fadeMs);
    setParams (params);
    reset();
}

void Carve::clearRun() noexcept
{
    trackMid.reset();
    trackSide.reset();
    lin.reset();
    zl.reset();
    cut.reset();
    gains.fill (1.0f);
    for (auto& t : track)
        t.fill (0.0);
    songAt.fill (-1);
    filled = 0;
    hops = 0;
    following = false;
    lastVocal = {};
    noted = {};
}

void Carve::reset() noexcept
{
    clearRun();
    for (auto* r : { &mode, &delta, &bypass, &midOnly })
        r->jump();
    sideRunning = midOnly.value < 1.0f;
    zlRunning = mode.value > 0.0f;
    runMid = midOnly.value > 0.0f;
    runSides = midOnly.value < 1.0f;
    tally = {};
}

void Carve::setParams (const CarveParams& p) noexcept
{
    params = p;
    CurveSettings s;
    s.room = p.room;
    s.rangeDb = p.rangeDb;
    s.speed = p.speed;
    s.focus = p.focus;
    s.listenLowHz = p.listenLowHz;
    s.listenHighHz = p.listenHighHz;
    cut.set (s);
    mode.set (p.mode == Mode::zeroLatency ? 1.0f : 0.0f);
    delta.set (p.delta ? 1.0f : 0.0f);
    bypass.set (p.bypass ? 1.0f : 0.0f);
    midOnly.set (p.midOnly ? 1.0f : 0.0f);
}

bool Carve::ask (const VocalSource& vocal, std::int64_t at) noexcept
{
    return vocal.frameAt (at, asked);
}

void Carve::endOfHop (const VocalSource& vocal) noexcept
{
    // The track's reading of this hop: the mid, plus the side's power while MID ONLY is off (or fading)
    vocalmap::VocalFrame scratch;
    trackMid.analyse (hopMid.data(), scratch);
    const bool wantSide = midOnly.value < 1.0f || midOnly.target < 1.0f;
    if (wantSide && ! sideRunning)
        trackSide.reset();   // it reads from empty: its long bands fill within 85 ms
    sideRunning = wantSide;
    if (sideRunning)
        trackSide.analyse (hopSide.data(), scratch);
    const long long h = hops++;
    auto& now = track[(size_t) (h % history)];
    const float sideShare = 1.0f - midOnly.value;
    for (int b = 0; b < BandAnalyser::numBands; ++b)
        now[(size_t) b] = trackMid.bandPower (b) + (sideRunning ? sideShare * trackSide.bandPower (b) : 0.0);

    // The curve for hop k, and the vocal's frame for it: first the one lined up with it, then ones XIAO has written
    // while it is up to LINEAR's latency, 100 ms and 200 ms behind this hop's end. Each counted from hop k's own song
    // position, so a jump in the song leaves the audio still in the carve with its own place
    const bool lined = mode.target < 0.5f;
    const long long k = h - (lined ? lineDelay : 0);
    bool found = false, first = false;
    if (k >= 0)
    {
        const std::int64_t at = songAt[(size_t) (k % history)];
        const std::int64_t ahead = (std::int64_t) (h - k) * hopSize;   // this hop's start, from hop k's
        const std::int64_t first0 = lined ? at : at + lag;              // ZERO LATENCY: the vocal centred on now
        first = found = ask (vocal, first0);
        if (! lined)
            found = found || ask (vocal, at);
        for (const std::int64_t behind : behindSamples)
            found = found || ask (vocal, at + ahead - behind);
    }
    ++tally.hops;
    if (found)
    {
        lastVocal = asked;
        ++(first ? tally.lined : tally.fallback);
    }
    else
        ++tally.missing;
    following = found;
    cut.update (track[(size_t) (std::max (0LL, k) % history)], found ? &asked : nullptr);
    std::array<float, BandAnalyser::numBands> curve {};
    for (int b = 0; b < BandAnalyser::numBands; ++b)
    {
        const float c = cut.cutDb (b);
        curve[(size_t) b] = c;
        gains[(size_t) b] = c > 0.0f ? std::pow (10.0f, -c / 20.0f) : 1.0f;
    }
    // NOTES: on the pitch of the frame this curve is made with (none without a frame, a pitch, or NOTES)
    noted.set (params.notes && found ? asked.pitchHz : 0.0f, curve,
               std::isfinite (params.rangeDb) ? std::clamp (params.rangeDb, 1.0f, 24.0f) : 12.0f, sr);
    if (zlRunning)
    {
        zl.steer (curve);
        zl.steerNotes (noted);
    }
}

void Carve::process (float* left, float* right, int numSamples, std::int64_t songSampleOfInput, const VocalSource& vocal) noexcept
{
    if (left == nullptr || numSamples <= 0)
        return;
    const bool mono = right == nullptr;
    if (mono)
        midOnly.value = midOnly.target = 1.0f;   // one side: its mid is all of it
    for (int i = 0; i < numSamples; ++i)
    {
        const float xl = fast::sane (left[i]);
        const float xr = mono ? xl : fast::sane (right[i]);
        const float xm = 0.5f * (xl + xr), xs = 0.5f * (xl - xr);
        if (filled == 0)
            songAt[(size_t) (hops % history)] = songSampleOfInput + i;
        hopMid[(size_t) filled] = xm;
        hopSide[(size_t) filled] = xs;
        const bool frameEnds = lin.push (xl, xr);
        if (++filled == hopSize)
        {
            filled = 0;
            endOfHop (vocal);
        }

        const float m = mode.next(), d = delta.next(), byp = bypass.next(), mid = midOnly.next();
        const bool linearRuns = m < 1.0f || mode.target < 1.0f;
        if (frameEnds && linearRuns && cut.cutting())
            lin.frame (gains, midOnly.target >= 0.5f, noted.any() ? &noted : nullptr);
        float xdl, xdr, dl, dr;
        lin.pull (xdl, xdr, dl, dr);

        // ZERO LATENCY: the bells on the mid, the sides, or both while MID ONLY fades
        float yl = xl, yr = xr;
        const bool zlWanted = m > 0.0f || mode.target > 0.0f;
        if (zlWanted && ! zlRunning)
            zl.reset();
        zlRunning = zlWanted;
        if (zlRunning && zl.active())
        {
            const bool wantMid = mid > 0.0f || midOnly.target > 0.0f, wantSides = mid < 1.0f || midOnly.target < 1.0f;
            if (wantMid && ! runMid)
                zl.restartChannel (0);
            if (wantSides && ! runSides)
            {
                zl.restartChannel (1);
                zl.restartChannel (2);
            }
            runMid = wantMid;
            runSides = wantSides;
            float x[3] { xm, xl, xr };
            const bool run[3] { runMid, runSides, runSides };
            zl.process (x, run);
            const float takenMid = xm - x[0];
            if (mid >= 1.0f)
            {
                yl = xl - takenMid;
                yr = xr - takenMid;
            }
            else if (mid <= 0.0f)
            {
                yl = x[1];
                yr = x[2];
            }
            else
            {
                yl = mid * (xl - takenMid) + (1.0f - mid) * x[1];
                yr = mid * (xr - takenMid) + (1.0f - mid) * x[2];
            }
        }
        else if (zlRunning)
        {
            runMid = runSides = false;   // nothing on the path: the states start empty when a bell comes in
            float x[3] { xm, xl, xr };
            const bool run[3] { false, false, false };
            zl.process (x, run);         // its control ticks go on
        }

        float outL, outR;
        if (m <= 0.0f && byp <= 0.0f && d <= 0.0f)
        {
            outL = xdl - dl;
            outR = xdr - dr;
        }
        else if (m >= 1.0f && byp <= 0.0f && d <= 0.0f)
        {
            outL = yl;
            outR = yr;
        }
        else if (byp >= 1.0f)
        {
            outL = m <= 0.0f ? xdl : (m >= 1.0f ? xl : xdl + m * (xl - xdl));
            outR = m <= 0.0f ? xdr : (m >= 1.0f ? xr : xdr + m * (xr - xdr));
        }
        else if (d >= 1.0f && byp <= 0.0f && (m <= 0.0f || m >= 1.0f))
        {
            outL = m <= 0.0f ? dl : xl - yl;
            outR = m <= 0.0f ? dr : xr - yr;
        }
        else
        {
            const float carvedL = (1.0f - m) * (xdl - dl) + m * yl, carvedR = (1.0f - m) * (xdr - dr) + m * yr;
            const float takenL = (1.0f - m) * dl + m * (xl - yl), takenR = (1.0f - m) * dr + m * (xr - yr);
            const float dryL = (1.0f - m) * xdl + m * xl, dryR = (1.0f - m) * xdr + m * xr;
            const float wetL = carvedL + d * (takenL - carvedL), wetR = carvedR + d * (takenR - carvedR);
            outL = wetL + byp * (dryL - wetL);
            outR = wetR + byp * (dryR - wetR);
        }
        if (! std::isfinite (outL + outR))
        {
            clearRun();
            outL = outR = 0.0f;
        }
        left[i] = outL;
        if (! mono)
            right[i] = outR;
    }
}
}
