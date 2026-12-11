#include "companion/dsp/Bells.h"
#include "companion/dsp/Fast.h"

#include <algorithm>
#include <cmath>

namespace xiao::companion
{
namespace
{
    constexpr float ln2 = 0.69314718f;

    float perTick (float ms, double sampleRate, int every) noexcept
    {
        const double ticks = (double) ms * 0.001 * sampleRate / every;
        return ticks <= 1.0 ? 1.0f : (float) (1.0 - std::exp (-1.0 / ticks));
    }

    // A cut bell's depth (dB, 0 or above) where (f/f0 - f0/f)^2 = u2: 10 log10 ((u2 + 1/(A Q)^2) / (u2 + (A/Q)^2)), with
    // A = 10^(-cut/40): given A^2 and Q^2
    float cutAt (float a2, float q2, float u2) noexcept
    {
        return fast::powerDb ((u2 + 1.0f / (a2 * q2)) / (u2 + a2 / q2));
    }
}

float BellCarve::bellCutDb (float cutDb, float q, float octaves) noexcept
{
    const float u = 2.0f * std::sinh (octaves * ln2);
    return cutAt (std::pow (10.0f, -cutDb / 20.0f), q * q, u * u);
}

void BellCarve::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    every = controlEvery * std::max (1, (int) std::lround (sr / 48000.0));
    gainCoef = perTick (gainGlideMs, sr, every);
    riseCoef = perTick (riseGlideMs, sr, every);
    centreCoef = perTick (centreGlideMs, sr, every);
    noteCoef = perTick (Notes::glideMs, sr, every);
    for (int b = 0; b < BandAnalyser::numBands; ++b)
        octaveOf[(size_t) b] = (float) std::log2 (BandAnalyser::centreHz (b));
    for (int b = 0; b < BandAnalyser::numBands; ++b)
        for (int j = 0; j < BandAnalyser::numBands; ++j)
        {
            const double r = BandAnalyser::centreHz (b) / BandAnalyser::centreHz (j);
            const double u = r - 1.0 / r;
            skirt[(size_t) b][(size_t) j] = (float) (u * u);
        }
    reset();
}

void BellCarve::reset() noexcept
{
    for (auto& s : slots)
        s = Slot {};
    for (auto& s : notes)
        s = Slot {};
    countdown = 0;
}

void BellCarve::restartChannel (int channel) noexcept
{
    for (auto& s : slots)
        s.state[(size_t) channel] = {};
    for (auto& s : notes)
        s.state[(size_t) channel] = {};
}

void BellCarve::steerNotes (const Notes& wanted) noexcept
{
    const float logQ = std::log2 (Notes::q());
    for (int h = 0; h < Notes::count; ++h)
    {
        auto& s = notes[(size_t) h];
        if (! (wanted.db[(size_t) h] > Notes::idleDb))
        {
            s.targetDb = 0.0f;
            continue;
        }
        const float o = std::log2 (wanted.hz[(size_t) h]);
        if (! s.used)
        {
            // A new note's bell starts on its note from 0 dB (its depth glides in)
            s.used = true;
            s.db = 0.0f;
            s.octave = o;
            s.logQ = logQ;
        }
        s.targetDb = wanted.db[(size_t) h];
        s.targetOctave = o;
        s.targetLogQ = logQ;
    }
}

void BellCarve::steer (const std::array<float, BandAnalyser::numBands>& cutDb) noexcept
{
    constexpr int count = BandAnalyser::numBands;
    std::array<float, count> left = cutDb;
    std::array<Wanted, maxBells> wanted {};
    int found = 0;
    while (found < maxBells)
    {
        int top = 0;
        for (int b = 1; b < count; ++b)
            if (left[(size_t) b] > left[(size_t) top])
                top = b;
        const float peak = left[(size_t) top];
        if (! (peak >= fitFloorDb))
            break;
        // Where what is left falls to half the peak, either side, between bands' centres (octaves)
        const float half = 0.5f * peak;
        const float spacingLow = count > 1 ? octaveOf[1] - octaveOf[0] : 0.2f;
        int a = top;
        while (a > 0 && left[(size_t) a - 1] > half)
            --a;
        float lo = octaveOf[0] - 0.5f * spacingLow;
        if (a > 0)
        {
            const float r0 = left[(size_t) a - 1], r1 = left[(size_t) a];
            lo = octaveOf[(size_t) a - 1] + (half - r0) / std::max (1.0e-6f, r1 - r0) * (octaveOf[(size_t) a] - octaveOf[(size_t) a - 1]);
        }
        int z = top;
        while (z < count - 1 && left[(size_t) z + 1] > half)
            ++z;
        float hi = octaveOf[(size_t) count - 1] + 0.5f * (octaveOf[(size_t) count - 1] - octaveOf[(size_t) count - 2]);
        if (z < count - 1)
        {
            const float r0 = left[(size_t) z + 1], r1 = left[(size_t) z];
            hi = octaveOf[(size_t) z + 1] - (half - r0) / std::max (1.0e-6f, r1 - r0) * (octaveOf[(size_t) z + 1] - octaveOf[(size_t) z]);
        }
        // The bell: at the band nearest the middle of that span, as deep as what is left there, as wide as the span
        const float middle = 0.5f * (lo + hi);
        int centre = top;
        for (int b = a; b <= z; ++b)
            if (std::abs (octaveOf[(size_t) b] - middle) < std::abs (octaveOf[(size_t) centre] - middle))
                centre = b;
        const float depth = left[(size_t) centre];
        if (! (depth >= fitFloorDb))
            break;
        const float width = std::max (0.05f, hi - lo);
        float q = std::clamp (1.0f / (2.0f * std::sinh (0.5f * width * ln2)), minQ, maxQ);
        const float a2 = std::pow (10.0f, -depth / 20.0f);
        {
            // Its skirt leaks at most leakDb into the nearest band the curve leaves alone (FOCUS's ranges hold, and an
            // uncut band stays uncut): narrower until it does, or as narrow as maxQ
            float nearest = 1.0e9f;
            for (int b = 0; b < count; ++b)
                if (cutDb[(size_t) b] < idleFloorDb)
                    nearest = std::min (nearest, skirt[(size_t) b][(size_t) centre]);
            if (nearest < 1.0e8f)
                while (q < maxQ && cutAt (a2, q * q, nearest) > leakDb)
                    q = std::min (maxQ, q * 1.2f);
        }
        const float q2 = q * q;
        for (int b = 0; b < count; ++b)
            left[(size_t) b] -= cutAt (a2, q2, skirt[(size_t) b][(size_t) centre]);
        wanted[(size_t) found++] = { centre, q, depth };
    }

    // Where their skirts overlap the bells add up: together they never cut deeper than the curve's deepest band (ROOM's
    // ceiling holds in ZERO LATENCY too)
    if (found > 1)
    {
        float deepestWanted = 0.0f, deepestMade = 0.0f;
        std::array<float, maxBells> a2 {};
        for (int w = 0; w < found; ++w)
            a2[(size_t) w] = std::pow (10.0f, -wanted[(size_t) w].db / 20.0f);
        for (int b = 0; b < count; ++b)
        {
            deepestWanted = std::max (deepestWanted, cutDb[(size_t) b]);
            float made = 0.0f;
            for (int w = 0; w < found; ++w)
                made += cutAt (a2[(size_t) w], wanted[(size_t) w].q * wanted[(size_t) w].q, skirt[(size_t) b][(size_t) wanted[(size_t) w].band]);
            deepestMade = std::max (deepestMade, made);
        }
        if (deepestMade > deepestWanted && deepestMade > 0.0f)
            for (int w = 0; w < found; ++w)
                wanted[(size_t) w].db *= deepestWanted / deepestMade;
    }

    // Each bell found to the nearest slot within matchOctaves, else to a free one; the rest let go. A slot cutting
    // reuseDb or more glides only within deepGlideOctaves of where it is now (E6): farther, it lets go here and the bell
    // starts afresh there, so a deep bell never sweeps across the others' places (where both cut, the cut dipped up to
    // 3.4 dB past the curve at ROOM 100 % for a hop or two)
    std::array<bool, maxBells> taken {};
    for (int w = 0; w < found; ++w)
    {
        const float o = octaveOf[(size_t) wanted[(size_t) w].band];
        int best = -1;
        float nearest = matchOctaves;
        for (int i = 0; i < maxBells; ++i)
        {
            const auto& s = slots[(size_t) i];
            if (s.used && ! taken[(size_t) i] && std::abs (s.targetOctave - o) <= nearest
                && (s.db < reuseDb || std::abs (s.octave - o) <= deepGlideOctaves))
            {
                nearest = std::abs (s.targetOctave - o);
                best = i;
            }
        }
        if (best < 0)
            for (int i = 0; i < maxBells && best < 0; ++i)
                if (! slots[(size_t) i].used)
                    best = i;
        if (best < 0)
        {
            // All in use: the shallowest that nothing has taken yet, if it is nearly off the path (its centre then glides
            // to the new place cutting under reuseDb: a deeper one sweeping across the curve would stack on the others).
            // Otherwise this bell, one of the shallowest found, waits for a slot
            float shallowest = reuseDb;
            for (int i = 0; i < maxBells; ++i)
                if (! taken[(size_t) i] && slots[(size_t) i].db < shallowest)
                {
                    shallowest = slots[(size_t) i].db;
                    best = i;
                }
        }
        if (best < 0)
            continue;
        auto& s = slots[(size_t) best];
        if (! s.used || std::abs (s.octave - o) > matchOctaves)
        {
            // A new bell, or a slot taken over from far away while it cuts under reuseDb: it starts where it is wanted
            // (from its depth now: a jump of its centre that small is no click, its coefficients ramp over a control tick)
            if (! s.used)
                s.db = 0.0f;
            s.used = true;
            s.octave = o;
            s.logQ = std::log2 (wanted[(size_t) w].q);
        }
        s.targetDb = wanted[(size_t) w].db;
        s.targetOctave = o;
        s.targetLogQ = std::log2 (wanted[(size_t) w].q);
        taken[(size_t) best] = true;
    }
    for (int i = 0; i < maxBells; ++i)
        if (! taken[(size_t) i])
            slots[(size_t) i].targetDb = 0.0f;
}

void BellCarve::control() noexcept
{
    for (auto& s : slots)
        control (s, gainCoef, centreCoef, riseCoef);
    for (auto& s : notes)
        control (s, noteCoef, noteCoef, noteCoef);
}

void BellCarve::control (Slot& s, float gainK, float centreK, float riseK) noexcept
{
    if (! s.used)
        return;
    s.db += (s.targetDb - s.db) * (s.targetDb > s.db ? riseK : gainK);   // deeper over riseK's time, back over gainK's
    s.octave += (s.targetOctave - s.octave) * centreK;
    s.logQ += (s.targetLogQ - s.logQ) * centreK;
    if (s.targetDb <= 0.0f && s.db < idleDb)
    {
        s.used = false;
        s.onPath = false;
        s.db = 0.0f;
        s.ramp = 0;
        return;
    }
    if (! s.onPath)
    {
        // Onto the path at 0 dB (the input to the bit) from empty states
        s.onPath = true;
        s.state = {};
        s.c = svf::bell (std::exp2 ((double) s.octave), std::exp2 ((double) s.logQ), 0.0, sr);
        s.madeDb = 0.0f;
        s.madeOctave = s.octave;
        s.madeLogQ = s.logQ;
    }
    if (std::abs (s.db - s.madeDb) > 1.0e-4f || std::abs (s.octave - s.madeOctave) > 1.0e-5f
        || std::abs (s.logQ - s.madeLogQ) > 1.0e-4f)
    {
        s.madeDb = s.db;
        s.madeOctave = s.octave;
        s.madeLogQ = s.logQ;
        const auto t = svf::bell (std::exp2 ((double) s.octave), std::exp2 ((double) s.logQ), -(double) s.db, sr);
        const float share = 1.0f / (float) every;
        s.stepA1 = (t.a1 - s.c.a1) * share;
        s.stepA2 = (t.a2 - s.c.a2) * share;
        s.stepA3 = (t.a3 - s.c.a3) * share;
        s.stepM1 = (t.m1 - s.c.m1) * share;
        s.c.k = t.k;
        s.ramp = every;
    }
    else
        s.ramp = 0;
}

void BellCarve::tick (Slot& s, float* x, const bool* run) noexcept
{
    if (s.ramp > 0)
    {
        --s.ramp;
        s.c.a1 += s.stepA1;
        s.c.a2 += s.stepA2;
        s.c.a3 += s.stepA3;
        s.c.m1 += s.stepM1;
    }
    for (int c = 0; c < channels; ++c)
        if (run[c])
            x[c] = svf::tick (s.c, s.state[(size_t) c], x[c]);
}

void BellCarve::process (float* x, const bool* run) noexcept
{
    if (--countdown <= 0)
    {
        countdown = every;
        control();
    }
    for (auto& s : slots)
        if (s.onPath)
            tick (s, x, run);
    // NOTES' bells side by side on what the eight leave: each takes the same input and adds what it changes. A bell is
    // its input plus a band-pass's share, and the notes lie apart, so this is their cascade to within a tenth of a dB, but
    // the four filters no longer wait on each other's output
    bool any = false;
    for (const auto& s : notes)
        any = any || s.onPath;
    if (! any)
        return;
    const float in[channels] { x[0], x[1], x[2] };
    for (auto& s : notes)
    {
        if (! s.onPath)
            continue;
        if (s.ramp > 0)
        {
            --s.ramp;
            s.c.a1 += s.stepA1;
            s.c.a2 += s.stepA2;
            s.c.a3 += s.stepA3;
            s.c.m1 += s.stepM1;
        }
        for (int c = 0; c < channels; ++c)
            if (run[c])
                x[c] += svf::tick (s.c, s.state[(size_t) c], in[c]) - in[c];
    }
}

bool BellCarve::active() const noexcept
{
    for (const auto& s : slots)
        if (s.onPath)
            return true;
    for (const auto& s : notes)
        if (s.onPath)
            return true;
    return false;
}

BellCarve::Bell BellCarve::bell (int i) const noexcept
{
    if (i < 0 || i >= maxBells || ! slots[(size_t) i].onPath)
        return { 1000.0f, 1.0f, 0.0f };
    const auto& s = slots[(size_t) i];
    return { std::exp2 (s.octave), std::exp2 (s.logQ), -s.db };
}

BellCarve::Bell BellCarve::target (int i) const noexcept
{
    if (i < 0 || i >= maxBells || ! slots[(size_t) i].used)
        return { 1000.0f, 1.0f, 0.0f };
    const auto& s = slots[(size_t) i];
    return { std::exp2 (s.targetOctave), std::exp2 (s.targetLogQ), -s.targetDb };
}

BellCarve::Bell BellCarve::note (int i) const noexcept
{
    if (i < 0 || i >= Notes::count || ! notes[(size_t) i].onPath)
        return { 1000.0f, 1.0f, 0.0f };
    const auto& s = notes[(size_t) i];
    return { std::exp2 (s.octave), std::exp2 (s.logQ), -s.db };
}

float BellCarve::responseDb (double hz) const noexcept
{
    double db = 0.0;
    for (const auto& s : slots)
        if (s.onPath)
            db += 10.0 * std::log10 (std::max (1.0e-30, svf::magnitude2 (s.c, hz, sr)));
    for (const auto& s : notes)
        if (s.onPath)
            db += 10.0 * std::log10 (std::max (1.0e-30, svf::magnitude2 (s.c, hz, sr)));
    return (float) db;
}
}
