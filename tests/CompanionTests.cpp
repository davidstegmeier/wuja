// xiao-cut-tests: XIAO CUT's claims (the companion, stage E: docs/COMPANION.md), measured. Each test is named group.what; a
// name on the command line runs the tests whose name contains it (ctest runs each group as a test of its own, cut.<group>);
// --list prints them.
//
// The signals are synthetic and known, so what should come out is known: a sung vowel (a band-limited sawtooth with
// vibrato through a vowel's formants, a Klatt cascade), s's and breaths (band-passed and broad noise), a synth (saw
// chords, detuned, and pink noise). What comes out is measured: band levels, spectra, gains, timings.

#include "companion/dsp/BandAnalyser.h"
#include "companion/dsp/Carve.h"
#include "companion/dsp/Curve.h"
#include "companion/dsp/Fft.h"
#include "render/Timing.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <new>
#include <random>
#include <string>
#include <vector>

// Every allocation counted, per thread: the audio thread's work must make none once prepared
namespace
{
thread_local long long allocations = 0;
}

void* operator new (std::size_t size)
{
    ++allocations;
    if (void* p = std::malloc (size == 0 ? 1 : size))
        return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }

using namespace xiao;
using namespace xiao::companion;

namespace
{
constexpr double rate = 48000.0;
constexpr double pi = 3.14159265358979323846;
constexpr float maskFromDb = -6.0f;   // MASK's threshold: what "covered" means when the tests measure how far it opens

struct Failure
{
    std::string what;
};

void expect (bool ok, const std::string& what)
{
    if (! ok)
        throw Failure { what };
}

std::string str (double v, int digits = 2)
{
    char b[64];
    std::snprintf (b, sizeof b, "%.*f", digits, v);
    return b;
}

void note (const std::string& what) { std::printf ("    %s\n", what.c_str()); }

double toDb (double power) { return 10.0 * std::log10 (std::max (power, 1.0e-30)); }

template <typename F>
double timeOf (F&& f)
{
    const auto t0 = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
}

// Signals ----------------------------------------------------------------------------------------------------------------
struct Vowel
{
    const char* name;
    std::array<double, 4> f, b;
};
const Vowel vowelA { "a", { 730.0, 1090.0, 2440.0, 3400.0 }, { 80.0, 100.0, 160.0, 250.0 } };
const Vowel vowelI { "i", { 270.0, 2290.0, 3010.0, 3500.0 }, { 60.0, 100.0, 150.0, 200.0 } };
const Vowel vowelO { "o", { 570.0, 840.0, 2410.0, 3300.0 }, { 70.0, 90.0, 150.0, 250.0 } };
const Vowel vowelE { "e", { 530.0, 1840.0, 2480.0, 3500.0 }, { 60.0, 100.0, 150.0, 200.0 } };
const std::array<const Vowel*, 4> vowelSet { &vowelA, &vowelE, &vowelI, &vowelO };

// PolyBLEP: the step's correction near a saw's wrap
double blep (double t, double dt)
{
    if (t < dt)
    {
        t /= dt;
        return t + t - t * t - 1.0;
    }
    if (t > 1.0 - dt)
    {
        t = (t - 1.0) / dt;
        return t * t + t + t + 1.0;
    }
    return 0.0;
}

struct Saw
{
    double phase = 0.0;
    double next (double hz, double sr)
    {
        const double dt = std::min (0.45, hz / sr);
        phase += dt;
        if (phase >= 1.0)
            phase -= 1.0;
        return 2.0 * phase - 1.0 - blep (phase, dt);
    }
};

// A two-pole resonator, unity at DC (Klatt), and RBJ band-pass
struct Resonator
{
    double a1 = 0.0, a2 = 0.0, b0 = 1.0, b1 = 0.0, b2 = 0.0, y1 = 0.0, y2 = 0.0, x1 = 0.0, x2 = 0.0;
    static Resonator klatt (double f, double bw, double sr)
    {
        Resonator r;
        const double q = std::exp (-pi * bw / sr);
        r.a1 = 2.0 * q * std::cos (2.0 * pi * f / sr);
        r.a2 = -q * q;
        r.b0 = 1.0 - r.a1 - r.a2;
        return r;
    }
    static Resonator highpass (double f, double q, double sr)
    {
        Resonator r;
        const double w = 2.0 * pi * std::min (f, 0.45 * sr) / sr, cw = std::cos (w), alpha = std::sin (w) / (2.0 * q);
        const double a0 = 1.0 + alpha;
        r.b0 = (1.0 + cw) / 2.0 / a0;
        r.b1 = -(1.0 + cw) / a0;
        r.b2 = (1.0 + cw) / 2.0 / a0;
        r.a1 = 2.0 * cw / a0;
        r.a2 = -(1.0 - alpha) / a0;
        return r;
    }
    static Resonator bandpass (double f, double q, double sr)
    {
        Resonator r;
        const double w = 2.0 * pi * std::min (f, 0.45 * sr) / sr, alpha = std::sin (w) / (2.0 * q), a0 = 1.0 + alpha;
        r.b0 = alpha / a0;
        r.b2 = -alpha / a0;
        r.a1 = 2.0 * std::cos (w) / a0;
        r.a2 = -(1.0 - alpha) / a0;
        return r;
    }
    double run (double x)
    {
        const double y = b0 * x + b1 * x1 + b2 * x2 + a1 * y1 + a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }
};

void normalise (std::vector<double>& y, double levelDb)
{
    double s = 0.0;
    for (const double v : y)
        s += v * v;
    const double now = std::sqrt (s / (double) std::max<size_t> (1, y.size()));
    const double g = now > 0.0 ? std::pow (10.0, levelDb / 20.0) / now : 0.0;
    for (auto& v : y)
        v *= g;
}

void fadeEdges (std::vector<double>& y, double sr, double ms)
{
    const size_t n = std::min (y.size() / 2, (size_t) (ms * 0.001 * sr));
    for (size_t i = 0; i < n; ++i)
    {
        const double g = 0.5 - 0.5 * std::cos (pi * (double) i / (double) n);
        y[i] *= g;
        y[y.size() - 1 - i] *= g;
    }
}

// A sung vowel: f0 with vibrato (cents, 5.5 Hz) through the vowel's four formants, its top (the sawtooth high-passed at
// 3.5 kHz, `air` of it) beside them as a produced vocal's air, RMS levelDb, a little breath
std::vector<double> vowel (double f0, double seconds, const Vowel& v, double sr, double levelDb, unsigned seed = 1,
                           double vibratoCents = 25.0, double air = 0.15)
{
    const auto n = (size_t) (seconds * sr);
    std::vector<double> y (n);
    std::array<Resonator, 4> formants;
    for (size_t k = 0; k < 4; ++k)
        formants[k] = Resonator::klatt (v.f[k], v.b[k], sr);
    auto airy = Resonator::bandpass (3000.0, 0.5, sr);
    auto top1 = Resonator::highpass (3500.0, 0.7071, sr), top2 = top1;
    std::mt19937 rng (seed);
    std::normal_distribution<double> noise (0.0, 1.0);
    Saw saw;
    for (size_t i = 0; i < n; ++i)
    {
        const double t = (double) i / sr;
        const double f = f0 * std::pow (2.0, vibratoCents / 1200.0 * std::sin (2.0 * pi * 5.5 * t));
        const double raw = saw.next (f, sr);
        double s = raw;
        for (auto& r : formants)
            s = r.run (s);
        y[i] = s + air * top2.run (top1.run (raw)) + 0.003 * airy.run (noise (rng));
    }
    fadeEdges (y, sr, 10.0);
    normalise (y, levelDb);
    return y;
}

// An s: noise band-passed twice around centreHz; a breath: noise through a broad band-pass at 1.5 kHz
std::vector<double> ess (double seconds, double sr, double levelDb, unsigned seed = 3, double centreHz = 6500.0)
{
    const auto n = (size_t) (seconds * sr);
    std::vector<double> y (n);
    auto a = Resonator::bandpass (centreHz, 1.2, sr), b = a;
    std::mt19937 rng (seed);
    std::normal_distribution<double> noise (0.0, 1.0);
    for (size_t i = 0; i < n; ++i)
        y[i] = b.run (a.run (noise (rng)));
    fadeEdges (y, sr, 15.0);
    normalise (y, levelDb);
    return y;
}

std::vector<double> breath (double seconds, double sr, double levelDb, unsigned seed = 5)
{
    const auto n = (size_t) (seconds * sr);
    std::vector<double> y (n);
    auto a = Resonator::bandpass (1500.0, 0.35, sr);
    std::mt19937 rng (seed);
    std::normal_distribution<double> noise (0.0, 1.0);
    for (size_t i = 0; i < n; ++i)
        y[i] = a.run (noise (rng));
    fadeEdges (y, sr, 20.0);
    normalise (y, levelDb);
    return y;
}

std::vector<float> toFloat (const std::vector<double>& y)
{
    std::vector<float> f (y.size());
    for (size_t i = 0; i < y.size(); ++i)
        f[i] = (float) y[i];
    return f;
}

std::vector<float> sine (double hz, double amplitude, double seconds, double sr, double phase = 0.0)
{
    std::vector<float> y ((size_t) (seconds * sr));
    for (size_t i = 0; i < y.size(); ++i)
        y[i] = (float) (amplitude * std::sin (2.0 * pi * hz * (double) i / sr + phase));
    return y;
}

// Pink noise (Paul Kellet's refined filter of white noise), about unit RMS before normalising
std::vector<double> pink (double seconds, double sr, unsigned seed)
{
    std::vector<double> y ((size_t) (seconds * sr));
    std::mt19937 rng (seed);
    std::normal_distribution<double> white (0.0, 1.0);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (auto& v : y)
    {
        const double w = white (rng);
        b0 = 0.99886 * b0 + w * 0.0555179;
        b1 = 0.99332 * b1 + w * 0.0750759;
        b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856;
        b4 = 0.55000 * b4 + w * 0.5329522;
        b5 = -0.7616 * b5 - w * 0.0168980;
        v = b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362;
        b6 = w * 0.115926;
    }
    return y;
}

// A synth to carve: saw chords (two saws a note, 8 cents apart; a bass note, the chord, its octave) changing every two
// seconds (Am, F, C, G), pink noise noiseDb under them, the whole at RMS levelDb
std::vector<float> synth (double seconds, double sr, double levelDb, unsigned seed = 9, double noiseDb = -12.0)
{
    static const std::array<std::array<double, 5>, 4> chords { {
        { 110.0, 220.0, 261.63, 329.63, 440.0 },     // Am
        { 87.31, 174.61, 220.0, 261.63, 349.23 },    // F
        { 130.81, 261.63, 329.63, 392.0, 523.25 },   // C
        { 98.0, 196.0, 246.94, 293.66, 392.0 } } };  // G
    const auto n = (size_t) (seconds * sr);
    std::vector<double> y (n, 0.0);
    std::array<Saw, 10> saws;
    for (size_t i = 0; i < n; ++i)
    {
        const auto& chord = chords[(size_t) ((double) i / sr / 2.0) % 4];
        double s = 0.0;
        for (size_t k = 0; k < 5; ++k)
            for (size_t d = 0; d < 2; ++d)
                s += saws[k * 2 + d].next (chord[k] * std::pow (2.0, (d == 0 ? -4.0 : 4.0) / 1200.0), sr);
        y[i] = s;
    }
    normalise (y, 0.0);
    auto p = pink (seconds, sr, seed);
    normalise (p, noiseDb);
    for (size_t i = 0; i < n; ++i)
        y[i] += p[i];
    fadeEdges (y, sr, 10.0);
    normalise (y, levelDb);
    return toFloat (y);
}

// A phrase: the parts one after another; where each lies, by kind
struct Part
{
    enum Kind { sung, s, breathing, gap } kind = gap;
    double seconds = 0.3;
    double f0 = 220.0;
    const Vowel* v = &vowelA;
    double levelDb = -18.0;
    double sHz = 6500.0;
};

using Ranges = std::vector<std::pair<size_t, size_t>>;

struct Phrase
{
    std::vector<float> audio;
    Ranges sung, noisy, gaps;   // samples
};

Phrase phrase (const std::vector<Part>& parts, double sr = rate)
{
    Phrase p;
    std::vector<double> y;
    unsigned seed = 3;
    for (const auto& part : parts)
    {
        const size_t from = y.size();
        std::vector<double> piece;
        ++seed;
        if (part.kind == Part::sung)
            piece = vowel (part.f0, part.seconds, *part.v, sr, part.levelDb, seed);
        else if (part.kind == Part::s)
            piece = ess (part.seconds, sr, part.levelDb, seed, part.sHz);
        else if (part.kind == Part::breathing)
            piece = breath (part.seconds, sr, part.levelDb, seed);
        else
            piece.assign ((size_t) (part.seconds * sr), 0.0);
        y.insert (y.end(), piece.begin(), piece.end());
        auto& where = part.kind == Part::sung ? p.sung : (part.kind == Part::gap ? p.gaps : p.noisy);
        where.emplace_back (from, y.size());
    }
    p.audio = toFloat (y);
    return p;
}

// The vocal and a track through two analysers and the curve, hop by hop, lined up (the same hop of each)
struct CurveRun
{
    std::vector<std::array<float, BandAnalyser::numBands>> cut, want, cover, vocal;
    std::vector<int> voiced;
    int hop = 256;
    size_t hopAt (size_t sample) const { return sample / (size_t) hop; }
};

CurveRun runCurve (const std::vector<float>& vocal, const std::vector<float>& track, const CurveSettings& settings,
                   double sr = rate, bool withVocal = true)
{
    BandAnalyser v, t;
    v.prepare (sr);
    t.prepare (sr);
    t.setVoicing (false);
    CutCurve c;
    c.prepare (sr, v.hop());
    c.set (settings);
    CurveRun run;
    run.hop = v.hop();
    const size_t length = std::min (vocal.size(), track.size());
    for (size_t at = 0; at + (size_t) run.hop <= length; at += (size_t) run.hop)
    {
        vocalmap::VocalFrame fv, ft;
        v.analyse (vocal.data() + at, fv);
        t.analyse (track.data() + at, ft);
        std::array<double, BandAnalyser::numBands> power {};
        for (int b = 0; b < BandAnalyser::numBands; ++b)
            power[(size_t) b] = t.bandPower (b);
        c.update (power, withVocal ? &fv : nullptr);
        std::array<float, BandAnalyser::numBands> cut {}, want {}, cover {}, voc {};
        for (int b = 0; b < BandAnalyser::numBands; ++b)
        {
            cut[(size_t) b] = c.cutDb (b);
            want[(size_t) b] = c.wantDb (b);
            cover[(size_t) b] = c.coverDb (b);
            voc[(size_t) b] = c.vocalDb (b);
        }
        run.cut.push_back (cut);
        run.want.push_back (want);
        run.cover.push_back (cover);
        run.vocal.push_back (voc);
        run.voiced.push_back (fv.voiced);
    }
    return run;
}

float deepest (const std::array<float, BandAnalyser::numBands>& a)
{
    return *std::max_element (a.begin(), a.end());
}

// The four vowels, 0.6 s each, 0.3 s apart, starting and ending in silence (tail seconds of it after the last)
std::vector<Part> vowels (double levelDb = -18.0, double tail = 1.8)
{
    std::vector<Part> parts { { Part::gap, 0.3 } };
    const std::array<double, 4> f0 { 220.0, 262.0, 330.0, 196.0 };
    for (size_t k = 0; k < 4; ++k)
    {
        parts.push_back ({ Part::sung, 0.6, f0[k], vowelSet[k], levelDb });
        parts.push_back ({ Part::gap, 0.3 });
    }
    parts.back().seconds = tail;
    return parts;
}

// The frames an analyser makes of a signal, hop by hop (the signal cut to whole hops)
std::vector<vocalmap::VocalFrame> framesOf (BandAnalyser& a, const std::vector<float>& x)
{
    std::vector<vocalmap::VocalFrame> frames;
    const int hop = a.hop();
    for (size_t at = 0; at + (size_t) hop <= x.size(); at += (size_t) hop)
    {
        vocalmap::VocalFrame f;
        a.analyse (x.data() + at, f);
        f.songSample = (std::int64_t) at;
        frames.push_back (f);
    }
    return frames;
}

// The vocal's frames by song position, as the vocal map would give them: the vocal analysed hop by hop from song sample 0
class TableVocal final : public VocalSource
{
public:
    TableVocal() = default;
    TableVocal (const std::vector<float>& vocal, double sr)
    {
        BandAnalyser a;
        a.prepare (sr);
        hop = a.hop();
        frames = framesOf (a, vocal);
    }
    bool frameAt (std::int64_t songSample, vocalmap::VocalFrame& out) const noexcept override
    {
        ++asked;
        if (songSample < 0 || hop <= 0)
            return false;
        const auto at = (size_t) (songSample / hop);
        if (at >= frames.size() || at < from || at >= to)
            return false;
        out = frames[at];
        return true;
    }
    std::vector<vocalmap::VocalFrame> frames;
    int hop = 256;
    size_t from = 0, to = (size_t) -1;   // only these hops are there (the rest: not written)
    mutable long long asked = 0;
};

// The vocal's frames as a first pass has them: only the hops XIAO has played (up to song sample `written`)
class BehindVocal final : public VocalSource
{
public:
    bool frameAt (std::int64_t songSample, vocalmap::VocalFrame& out) const noexcept override
    {
        if (songSample < 0)
            return false;
        const auto at = (size_t) (songSample / hop);
        if (at >= frames.size() || (std::int64_t) (at + 1) * hop > written)
            return false;
        out = frames[at];
        return true;
    }
    std::vector<vocalmap::VocalFrame> frames;
    int hop = 256;
    std::int64_t written = 0;
};

struct Stereo
{
    std::vector<float> l, r;
};

// A track through a carve, block by block from song sample 0; the output lined up with the input (latency taken off)
Stereo carve (const Stereo& in, const VocalSource& vocal, const CarveParams& p, double sr = rate, int block = 512,
              bool alignOutput = true)
{
    Carve c;
    c.prepare (sr);
    c.setParams (p);
    c.reset();
    const int latency = c.latency();
    const size_t n = in.l.size();
    Stereo out { std::vector<float> (n + (size_t) latency, 0.0f), std::vector<float> (n + (size_t) latency, 0.0f) };
    std::copy (in.l.begin(), in.l.end(), out.l.begin());
    std::copy (in.r.begin(), in.r.end(), out.r.begin());
    for (size_t at = 0; at < out.l.size(); at += (size_t) block)
    {
        const int count = (int) std::min ((size_t) block, out.l.size() - at);
        c.process (out.l.data() + at, out.r.data() + at, count, (std::int64_t) at, vocal);
    }
    if (alignOutput)
    {
        out.l.erase (out.l.begin(), out.l.begin() + latency);
        out.r.erase (out.r.begin(), out.r.begin() + latency);
    }
    else
    {
        out.l.resize (n);
        out.r.resize (n);
    }
    return out;
}

Stereo dual (const std::vector<float>& mono) { return { mono, mono }; }

// A wide track: the synth on the left, another take of it (other noise, the chords' saws in other phases) on the right
Stereo wide (double seconds, double sr, double levelDb)
{
    return { synth (seconds, sr, levelDb, 9), synth (seconds, sr, levelDb, 17) };
}

// What a band lost, dB, between two signals over ranges (mean squares through the analyser, the hops in the ranges)
std::array<double, BandAnalyser::numBands> bandLoss (const std::vector<float>& before, const std::vector<float>& after,
                                                     const Ranges& ranges, double sr = rate)
{
    BandAnalyser a, b;
    a.prepare (sr);
    b.prepare (sr);
    a.setVoicing (false);
    b.setVoicing (false);
    std::array<double, BandAnalyser::numBands> pa {}, pb {};
    const int hop = a.hop();
    for (size_t at = 0; at + (size_t) hop <= std::min (before.size(), after.size()); at += (size_t) hop)
    {
        vocalmap::VocalFrame f;
        a.analyse (before.data() + at, f);
        b.analyse (after.data() + at, f);
        bool inside = false;
        for (const auto& [from, to] : ranges)
            inside = inside || (at >= from + 4096 && at + (size_t) hop <= to);   // the long window inside the range
        if (! inside)
            continue;
        for (int k = 0; k < BandAnalyser::numBands; ++k)
        {
            pa[(size_t) k] += a.bandPower (k);
            pb[(size_t) k] += b.bandPower (k);
        }
    }
    std::array<double, BandAnalyser::numBands> loss {};
    for (int k = 0; k < BandAnalyser::numBands; ++k)
        loss[(size_t) k] = toDb (pa[(size_t) k]) - toDb (pb[(size_t) k]);
    return loss;
}

double rmsDb (const std::vector<float>& x, size_t from = 0, size_t to = (size_t) -1)
{
    to = std::min (to, x.size());
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += (double) x[i] * x[i];
    return toDb (s / (double) std::max<size_t> (1, to - from));
}

// The largest second difference: a click shows as a step there, a smooth signal as its own curvature
double roughest (const std::vector<float>& x, size_t from, size_t to)
{
    double worst = 0.0;
    for (size_t i = std::max<size_t> (from, 2); i < std::min (to, x.size()); ++i)
        worst = std::max (worst, std::abs ((double) x[i] - 2.0 * x[i - 1] + x[i - 2]));
    return worst;
}

// TUNE's pitch in the frames, as XIAO's tap writes it while TUNE is on: each sung part's note, 0 elsewhere (a frame whose
// hop starts in a sung part)
void pitch (TableVocal& v, const std::vector<Part>& parts, double sr = rate)
{
    size_t from = 0;
    std::vector<std::pair<size_t, double>> ends;
    for (const auto& part : parts)
    {
        from += (size_t) (part.seconds * sr);
        ends.emplace_back (from, part.kind == Part::sung ? part.f0 : 0.0);
    }
    for (auto& f : v.frames)
    {
        f.pitchHz = 0.0f;
        for (const auto& [end, f0] : ends)
            if ((size_t) f.songSample < end)
            {
                f.pitchHz = (float) f0;
                break;
            }
    }
}

// The power at hz (a DFT bin of Hann blocks of 8192, every 4096) over the ranges, each from 4096 samples in
double powerAt (const std::vector<float>& x, double hz, const Ranges& ranges, double sr = rate)
{
    constexpr size_t n = 8192;
    double sum = 0.0;
    for (const auto& [from, to] : ranges)
        for (size_t at = from + 4096; at + n <= std::min (to, x.size()); at += n / 2)
        {
            double re = 0.0, im = 0.0;
            const double w = 2.0 * pi * hz / sr;
            for (size_t i = 0; i < n; ++i)
            {
                const double g = (0.5 - 0.5 * std::cos (2.0 * pi * (double) i / (double) n)) * x[at + i];
                re += g * std::cos (w * (double) i);
                im -= g * std::sin (w * (double) i);
            }
            sum += re * re + im * im;
        }
    return sum;
}

// The tests ---------------------------------------------------------------------------------------------------------------
struct Test
{
    std::string name;
    std::function<void()> run;
};

std::vector<Test> tests()
{
    std::vector<Test> t;

    // The FFTs ----------------------------------------------------------------------------------------------------------
    t.push_back ({ "fft.real", [] {
        std::mt19937 rng (7);
        std::uniform_real_distribution<float> u (-1.0f, 1.0f);
        for (const int n : { 8, 16, 64, 1024, 4096 })
        {
            std::vector<float> x ((size_t) n), re ((size_t) n / 2 + 1), im ((size_t) n / 2 + 1), work ((size_t) n), back ((size_t) n);
            for (auto& v : x)
                v = u (rng);
            RealFft f;
            f.prepare (n);
            f.forward (x.data(), re.data(), im.data(), work.data());
            double worst = 0.0;
            for (int k = 0; k <= n / 2; ++k)
            {
                std::complex<double> s {};
                for (int i = 0; i < n; ++i)
                    s += (double) x[(size_t) i] * std::polar (1.0, -2.0 * pi * k * i / n);
                worst = std::max (worst, std::abs (s - std::complex<double> (re[(size_t) k], im[(size_t) k])));
            }
            expect (worst < 1.0e-4 * std::sqrt ((double) n), "n " + std::to_string (n) + ": forward off by " + str (worst, 6));
            f.inverse (re.data(), im.data(), back.data(), work.data());
            double off = 0.0;
            for (int i = 0; i < n; ++i)
                off = std::max (off, std::abs ((double) back[(size_t) i] / n - x[(size_t) i]));
            expect (off < 1.0e-5, "n " + std::to_string (n) + ": inverse (forward) off by " + str (off, 7));
        }
        note ("forward against a direct DFT, and back, at 8 to 4096 points");
    } });

    t.push_back ({ "fft.complex", [] {
        std::mt19937 rng (9);
        std::uniform_real_distribution<float> u (-1.0f, 1.0f);
        for (const int n : { 4, 8, 32, 2048 })
        {
            std::vector<float> re ((size_t) n), im ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                re[(size_t) i] = u (rng);
                im[(size_t) i] = u (rng);
            }
            const auto r0 = re, i0 = im;
            ComplexFft f;
            f.prepare (n);
            f.forward (re.data(), im.data());
            double worst = 0.0;
            for (int k = 0; k < n; ++k)
            {
                std::complex<double> s {};
                for (int i = 0; i < n; ++i)
                    s += std::complex<double> (r0[(size_t) i], i0[(size_t) i]) * std::polar (1.0, -2.0 * pi * k * i / n);
                worst = std::max (worst, std::abs (s - std::complex<double> (re[(size_t) k], im[(size_t) k])));
            }
            expect (worst < 1.0e-4 * std::sqrt ((double) n), "n " + std::to_string (n) + ": off by " + str (worst, 6));
            f.inverse (re.data(), im.data());
            double off = 0.0;
            for (int i = 0; i < n; ++i)
                off = std::max ({ off, std::abs ((double) re[(size_t) i] / n - r0[(size_t) i]),
                                  std::abs ((double) im[(size_t) i] / n - i0[(size_t) i]) });
            expect (off < 1.0e-5, "n " + std::to_string (n) + ": inverse (forward) off by " + str (off, 7));
        }
    } });

    // The band analyser ---------------------------------------------------------------------------------------------------
    t.push_back ({ "analyser.layout", [] {
        double last = 0.0;
        for (int b = 0; b < BandAnalyser::numBands; ++b)
        {
            const double c = BandAnalyser::centreHz (b), lo = BandAnalyser::edgeHz (b), hi = BandAnalyser::edgeHz (b + 1);
            expect (lo < c && c < hi && c > last, "band " + std::to_string (b) + " is out of order");
            last = c;
        }
        expect (std::abs (BandAnalyser::centreHz (0) - 50.0) < 1.0e-6 && std::abs (BandAnalyser::centreHz (47) - 18000.0) < 1.0e-3,
                "the centres do not run from 50 Hz to 18 kHz");
        for (const double sr : { 44100.0, 48000.0, 96000.0 })
        {
            BandAnalyser a;
            a.prepare (sr);
            std::string line;
            int from1 = -1, from0 = -1;
            for (int b = 0; b < BandAnalyser::numBands; ++b)
            {
                if (from1 < 0 && a.windowSize (b) == a.windowSize (BandAnalyser::numBands - 1) * 2)
                    from1 = b;
                if (from0 < 0 && a.windowSize (b) == a.windowSize (BandAnalyser::numBands - 1))
                    from0 = b;
            }
            note (str (sr / 1000.0, 1) + " kHz: hop " + std::to_string (a.hop()) + "; windows "
                  + std::to_string (a.windowSize (0)) + " (to band " + std::to_string (from1 - 1) + ", "
                  + str (BandAnalyser::edgeHz (from1), 0) + " Hz), " + std::to_string (a.windowSize (from1)) + " (to band "
                  + std::to_string (from0 - 1) + ", " + str (BandAnalyser::edgeHz (from0), 0) + " Hz), "
                  + std::to_string (a.windowSize (47)) + " above");
        }
        std::string centres;
        for (int b = 0; b < BandAnalyser::numBands; b += 6)
            centres += str (BandAnalyser::centreHz (b), 0) + " (" + str (BandAnalyser::edgeHz (b + 1) - BandAnalyser::edgeHz (b), 0)
                       + " wide) ";
        note ("centres every sixth band, Hz: " + centres);
    } });

    t.push_back ({ "analyser.scale", [] {
        // A sine centred in each band reads its RMS level (20 log10 A - 3 dB) there, at three rates and two levels
        for (const double sr : { 44100.0, 48000.0, 96000.0 })
            for (const double amplitude : { 0.5, 0.01 })
            {
                double worst = 0.0, worstByte = 0.0;
                int worstBand = 0;
                for (int b = 0; b < BandAnalyser::numBands; ++b)
                {
                    const double hz = BandAnalyser::centreHz (b);
                    if (hz > 0.45 * sr)
                        continue;
                    BandAnalyser a;
                    a.prepare (sr);
                    const auto x = sine (hz, amplitude, 0.4, sr, 0.3 + 0.1 * b);
                    const auto frames = framesOf (a, x);
                    // From the time the long window is full: each hop that read the band
                    const double want = 20.0 * std::log10 (amplitude) - 3.0103;
                    for (size_t h = (size_t) (4096.0 * sr / 48000.0 / a.hop()) + 4; h < frames.size(); ++h)
                    {
                        worstByte = std::max (worstByte, std::abs (vocalmap::decodeDb (frames[h].bandsDb[b]) - want));
                        (void) h;
                    }
                    const double off = std::abs (a.bandDb (b) - want);
                    if (off > worst)
                    {
                        worst = off;
                        worstBand = b;
                    }
                }
                note (str (sr / 1000.0, 1) + " kHz, A " + str (amplitude, 2) + ": furthest off " + str (worst, 3) + " dB (band "
                      + std::to_string (worstBand) + "), the frame's byte " + str (worstByte, 3) + " dB");
                expect (worst < 0.1, "a band reads its centred sine " + str (worst, 3) + " dB off");
                expect (worstByte < 0.35, "a frame's byte is " + str (worstByte, 3) + " dB off");
            }
    } });

    t.push_back ({ "analyser.alias", [] {
        // The two long windows run at a half and an eighth of the rate: a loud tone where their filters would fold it onto
        // the bands they read (6 kHz - 250 Hz, 12 kHz + 250 Hz, 24 kHz - 250 Hz at 48 kHz) stays 60 dB under itself there
        double worst = -200.0;
        for (const double hz : { 5750.0, 6250.0, 12250.0, 11750.0, 23750.0 })
        {
            BandAnalyser a;
            a.prepare (rate);
            const auto frames = framesOf (a, sine (hz, 0.5, 0.5, rate));
            (void) frames;
            for (int b = 0; b < BandAnalyser::numBands; ++b)
                if (a.windowSize (b) > 1024)   // the bands of the two long windows
                    worst = std::max (worst, (double) a.bandDb (b) - (20.0 * std::log10 (0.5) - 3.0103));
        }
        note ("tones at 5.75, 6.25, 11.75, 12.25 and 23.75 kHz: the long windows' bands at most " + str (worst, 1)
              + " dB under the tone");
        expect (worst < -60.0, "a tone folds onto the low bands at " + str (worst, 1) + " dB");
    } });

    t.push_back ({ "analyser.noise", [] {
        // White noise of mean square s2: a band of width W reads s2 W / (rate / 2)
        BandAnalyser a;
        a.prepare (rate);
        std::mt19937 rng (21);
        std::normal_distribution<float> g (0.0f, 0.1f);
        std::vector<float> x ((size_t) (4.0 * rate));
        for (auto& v : x)
            v = g (rng);
        std::array<double, BandAnalyser::numBands> sum {};
        int count = 0;
        for (size_t at = 0; at + 256 <= x.size(); at += 256)
        {
            vocalmap::VocalFrame f;
            a.analyse (x.data() + at, f);
            if (at < 8192)
                continue;
            for (int b = 0; b < BandAnalyser::numBands; ++b)
                sum[(size_t) b] += a.bandPower (b);
            ++count;
        }
        double worst = 0.0;
        for (int b = 0; b < BandAnalyser::numBands; ++b)
        {
            const double width = BandAnalyser::edgeHz (b + 1) - BandAnalyser::edgeHz (b);
            const double want = toDb (0.01 * width / (0.5 * rate));
            worst = std::max (worst, std::abs (toDb (sum[(size_t) b] / count) - want));
        }
        note ("white noise: every band within " + str (worst, 2) + " dB of its mean square");
        expect (worst < 1.5, "a band reads noise " + str (worst, 2) + " dB off");
    } });

    t.push_back ({ "analyser.voiced", [] {
        BandAnalyser a;
        a.prepare (rate);
        const auto share = [] (const std::vector<vocalmap::VocalFrame>& f, size_t from, size_t to, int above)
        {
            int n = 0, yes = 0;
            for (size_t i = from; i < std::min (to, f.size()); ++i, ++n)
                yes += f[i].voiced > above ? 1 : 0;
            return n > 0 ? (double) yes / n : 0.0;
        };
        // Vowels at several pitches (the hops from 60 ms in, the windows full)
        double lowest = 1.0;
        for (const double f0 : { 98.0, 165.0, 220.0, 330.0, 523.0, 784.0 })
            for (const auto* v : vowelSet)
            {
                a.reset();
                const auto f = framesOf (a, toFloat (vowel (f0, 0.6, *v, rate, -18.0, (unsigned) f0)));
                const double s = share (f, 12, f.size() - 12, 200);
                lowest = std::min (lowest, s);
                expect (s > 0.9, std::string ("the vowel ") + v->name + " at " + str (f0, 0) + " Hz is voiced in "
                                     + str (100.0 * s, 0) + " % of its hops");
            }
        // s's, breaths and silence: never sure
        double most = 0.0;
        for (const double hz : { 4500.0, 6500.0, 9000.0 })
        {
            a.reset();
            const auto f = framesOf (a, toFloat (ess (0.5, rate, -22.0, (unsigned) hz, hz)));
            most = std::max (most, share (f, 12, f.size() - 12, 40));
        }
        for (const double level : { -24.0, -36.0 })
        {
            a.reset();
            const auto f = framesOf (a, toFloat (breath (0.5, rate, level)));
            most = std::max (most, share (f, 12, f.size() - 12, 40));
        }
        a.reset();
        const auto quiet = framesOf (a, std::vector<float> ((size_t) rate / 2, 0.0f));
        for (const auto& f : quiet)
            expect (f.voiced == 0 && f.levelDb <= vocalmap::floorDb + 0.01f, "silence reads as sung");
        note ("vowels (98 to 784 Hz, four vowels): at least " + str (100.0 * lowest, 0)
              + " % of hops over 200/255; s's and breaths: at most " + str (100.0 * most, 0) + " % over 40/255");
        expect (most < 0.05, "s's or breaths read as sung in " + str (100.0 * most, 0) + " % of hops");
    } });

    t.push_back ({ "analyser.safety", [] {
        BandAnalyser a;
        a.prepare (rate);
        auto x = toFloat (vowel (220.0, 0.5, vowelA, rate, -18.0));
        for (size_t i = 3000; i < 3100; ++i)
            x[i] = (i % 3 == 0) ? std::numeric_limits<float>::quiet_NaN() : (i % 3 == 1 ? std::numeric_limits<float>::infinity() : -1.0e30f);
        const auto before = allocations;
        const auto f = framesOf (a, x);
        (void) before;
        for (const auto& fr : f)
            expect (std::isfinite (fr.levelDb), "a level is not finite");
        // After the bad samples have left the longest window, it reads as before
        a.reset();
        const auto clean = framesOf (a, toFloat (vowel (220.0, 0.5, vowelA, rate, -18.0)));
        for (size_t h = 40; h < f.size(); ++h)
            for (int b = 0; b < BandAnalyser::numBands; ++b)
                expect (f[h].bandsDb[b] == clean[h].bandsDb[b], "it does not recover from NaN and inf");
        // No allocation in analyse
        vocalmap::VocalFrame fr;
        const auto was = allocations;
        for (int k = 0; k < 400; ++k)
            a.analyse (x.data() + 256 * (k % 80), fr);
        const auto made = allocations - was;
        expect (made == 0, std::to_string (made) + " allocations in analyse");
    } });

    // CPU ---------------------------------------------------------------------------------------------------------------
    t.push_back ({ "lookup.behind", [] {
        // A first pass with XIAO behind the companion (ASIO-Guard, an export): only the frames XIAO has written are there.
        // Blocks of 512; before each, XIAO has played up to the end of the companion's block less `behind`. The carve takes
        // the frames lined up when they are there and older ones while XIAO is up to 200 ms behind; past that, no cut
        const auto p = phrase (vowels());
        const double seconds = (double) p.audio.size() / rate;
        const auto track = synth (seconds, rate, -12.0);
        const TableVocal all (p.audio, rate);
        const auto run = [&] (std::int64_t behind, Carve::Counts& counts)
        {
            BehindVocal v;
            v.frames = all.frames;
            v.hop = all.hop;
            Carve c;
            c.prepare (rate);
            c.setParams ({});
            c.reset();
            auto l = track, r = track;
            double sum = 0.0;
            int n = 0;
            for (size_t at = 0; at + 512 <= l.size(); at += 512)
            {
                v.written = behind < 0 ? (std::int64_t) l.size() : (std::int64_t) at + 512 - behind;
                c.process (l.data() + at, r.data() + at, 512, (std::int64_t) at, v);
                for (const auto& [from, to] : p.sung)
                    if (at >= from + 9600 && at + 512 <= to)
                    {
                        sum += c.curve().deepestDb();
                        ++n;
                    }
            }
            counts = c.counts();
            return sum / std::max (1, n);
        };
        Carve::Counts counts;
        const double ideal = run (-1, counts);
        std::string line;
        for (const std::int64_t behind : { 0, 1024, 2048, 4096, 6750, 9000, 12000 })
        {
            const double cut = run (behind, counts);
            const double hops = (double) std::max (1LL, counts.hops);
            line += str (1000.0 * (double) behind / rate, 0) + " ms: " + str (100.0 * cut / ideal, 0) + " % (lined up "
                    + str (100.0 * (double) counts.lined / hops, 0) + " %, later " + str (100.0 * (double) counts.fallback / hops, 0)
                    + " %, none " + str (100.0 * (double) counts.missing / hops, 0) + " %); ";
            if (behind == 0)
                expect (cut > 0.99 * ideal, "XIAO in step: the carve is not the full one");
            else if (behind <= 9000)
                expect (cut > 0.6 * ideal, "XIAO " + std::to_string (behind) + " samples behind: hardly any cut");
            else
                expect (cut < 0.5 * ideal, "XIAO 250 ms behind: frames that cannot be there are used");
        }
        note ("the cut while singing against the one with every frame, XIAO behind by " + line);
    } });

    // Blocks, safety, what it does ------------------------------------------------------------------------------------
    t.push_back ({ "blocks.sizes", [] {
        // The same output, to the bit, whatever the block size from 1 to 4096, in both modes and with MID ONLY off
        std::vector<Part> parts { { Part::gap, 0.2 }, { Part::sung, 0.7, 220.0, &vowelA }, { Part::s, 0.2 },
                                  { Part::sung, 0.6, 262.0, &vowelE }, { Part::gap, 0.5 } };
        const auto p = phrase (parts);
        const TableVocal vocal (p.audio, rate);
        const auto in = wide ((double) p.audio.size() / rate, rate, -12.0);
        int runs = 0;
        for (const auto mode : { Mode::linear, Mode::zeroLatency })
            for (const bool mid : { true, false })
            {
                CarveParams c;
                c.mode = mode;
                c.midOnly = mid;
                c.room = 0.8f;
                const auto ref = carve (in, vocal, c, rate, 512, false);
                for (const int block : { 1, 2, 3, 7, 64, 100, 255, 256, 511, 1000, 2048, 4096 })
                {
                    const auto out = carve (in, vocal, c, rate, block, false);
                    for (size_t i = 0; i < ref.l.size(); ++i)
                        expect (out.l[i] == ref.l[i] && out.r[i] == ref.r[i],
                                "block " + std::to_string (block) + ": sample " + std::to_string (i) + " differs");
                    ++runs;
                }
            }
        note (std::to_string (runs) + " runs, blocks of 1 to 4096 samples, both modes, MID ONLY on and off: the same to the bit");
    } });

    t.push_back ({ "safety.nonfinite", [] {
        // NaN, inf and huge samples in the track, and a vocal frame that says everything: the output stays finite and
        // bounded, and comes back to what a clean run gives
        const auto p = phrase (vowels());
        const TableVocal vocal (p.audio, rate);
        auto loud = vocal;
        for (auto& f : loud.frames)
        {
            f.voiced = 255;
            for (auto& b : f.bandsDb)
                b = 255;
        }
        const auto clean = wide ((double) p.audio.size() / rate, rate, -12.0);
        auto bad = clean;
        const size_t at = (size_t) (1.2 * rate);
        for (size_t i = 0; i < 300; ++i)
        {
            const float v = i % 4 == 0 ? std::numeric_limits<float>::quiet_NaN()
                          : (i % 4 == 1 ? std::numeric_limits<float>::infinity()
                                        : (i % 4 == 2 ? -std::numeric_limits<float>::infinity() : 1.0e30f));
            bad.l[at + i] = v;
            bad.r[at + i * 2 % 300] = v;
        }
        for (const auto mode : { Mode::linear, Mode::zeroLatency })
        {
            CarveParams c;
            c.mode = mode;
            c.room = 1.0f;
            const auto a = carve (clean, vocal, c), b = carve (bad, vocal, c), e = carve (clean, loud, c);
            double worst = 0.0;
            for (size_t i = 0; i < b.l.size(); ++i)
            {
                expect (std::isfinite (b.l[i]) && std::isfinite (b.r[i]) && std::isfinite (e.l[i]), "an output is not finite");
                worst = std::max ({ worst, (double) std::abs (b.l[i]), (double) std::abs (b.r[i]) });
            }
            // Three seconds on, what it gives is a clean run's to -60 dB
            const size_t from = at + (size_t) (3.0 * rate);
            double diff = 0.0, ref = 0.0;
            for (size_t i = from; i < a.l.size(); ++i)
            {
                diff += ((double) b.l[i] - a.l[i]) * ((double) b.l[i] - a.l[i]);
                ref += (double) a.l[i] * a.l[i];
            }
            const double off = toDb (diff / std::max (1.0e-30, ref));
            float deepest = 0.0f;
            Carve probe;
            probe.prepare (rate);
            probe.setParams (c);
            auto l = clean.l, r = clean.r;
            for (size_t k = 0; k + 256 <= l.size(); k += 256)
            {
                probe.process (l.data() + k, r.data() + k, 256, (std::int64_t) k, loud);
                deepest = std::max (deepest, probe.curve().deepestDb());
            }
            note (std::string (mode == Mode::linear ? "LINEAR" : "ZERO LATENCY") + ": the loudest output " + str (worst, 1)
                  + ", three seconds after the bad samples " + str (off, 1) + " dB off a clean run; a frame of everything cuts "
                  + str (deepest, 2) + " dB at most");
            expect (worst <= 4000.0, "the output runs away");
            expect (off < -60.0, "it does not come back");
            expect (deepest <= 12.0f + 1.0e-3f, "a frame of everything cuts past the ceiling");
        }
    } });

    t.push_back ({ "safety.allocation", [] {
        // No allocation once prepared: playing, cutting, every switch
        const auto p = phrase (vowels());
        const TableVocal vocal (p.audio, rate);
        const auto in = wide ((double) p.audio.size() / rate, rate, -12.0);
        Carve c;
        c.prepare (rate);
        CarveParams params;
        c.setParams (params);
        c.reset();
        auto l = in.l, r = in.r;
        const auto before = allocations;
        for (size_t at = 0, k = 0; at + 512 <= l.size(); at += 512, ++k)
        {
            params.mode = (k / 40) % 2 == 0 ? Mode::linear : Mode::zeroLatency;
            params.midOnly = (k / 25) % 2 == 0;
            params.delta = (k / 33) % 3 == 1;
            params.bypass = (k / 29) % 4 == 3;
            params.focus = (Focus) ((k / 17) % 4);
            c.setParams (params);
            c.process (l.data() + at, r.data() + at, 512, (std::int64_t) at, vocal);
        }
        const auto made = allocations - before;
        note (std::to_string (made) + " allocations while playing and switching every control");
        expect (made == 0, std::to_string (made) + " allocations in process");
    } });

    t.push_back ({ "room.default", [] {
        // What it does at its defaults (ROOM 50 %, LINEAR, MID ONLY, FOCUS ALL) on a dense wide synth 6 dB over a singing
        // phrase: how far the vocal's covered bands open up (the curve's own cover: the spread track over the vocal; covered
        // by MASK's -6 dB, as E2 measured it, whatever the carve's own threshold), how many come clear, and how much quieter
        // the track gets. The synth buries the vocal here, past the payoff: the tuned carve takes less than E2's did
        std::vector<Part> parts { { Part::gap, 0.3 } };
        for (int k = 0; k < 8; ++k)
        {
            parts.push_back ({ Part::sung, 0.55, 220.0 * std::pow (2.0, (k % 5) / 12.0), vowelSet[(size_t) k % 4] });
            parts.push_back ({ k % 3 == 1 ? Part::s : Part::gap, 0.15 });
        }
        parts.push_back ({ Part::gap, 1.0 });
        const auto p = phrase (parts);
        const double seconds = (double) p.audio.size() / rate;
        const TableVocal vocal (p.audio, rate);
        const auto in = wide (seconds, rate, -12.0);
        for (const float room : { 0.5f, 1.0f })
        {
            CarveParams c;
            c.room = room;
            const auto out = carve (in, vocal, c);
            // The vocal, the track before and after, through the analyser; the cover as the curve reads it
            BandAnalyser av, tb, ta;
            for (auto* a : { &av, &tb, &ta })
                a->prepare (rate);
            tb.setVoicing (false);
            ta.setVoicing (false);
            CutCurve before, after;
            CurveSettings s;
            for (auto* k : { &before, &after })
            {
                k->prepare (rate, 256);
                k->set (s);
            }
            std::vector<float> midIn (in.l.size()), midOut (out.l.size());
            for (size_t i = 0; i < midIn.size(); ++i)
            {
                midIn[i] = 0.5f * (in.l[i] + in.r[i]);
                midOut[i] = 0.5f * (out.l[i] + out.r[i]);
            }
            double opened = 0.0;
            long long covered = 0, cleared = 0;
            for (size_t at = 0; at + 256 <= p.audio.size(); at += 256)
            {
                vocalmap::VocalFrame fv, f;
                av.analyse (p.audio.data() + at, fv);
                tb.analyse (midIn.data() + at, f);
                ta.analyse (midOut.data() + at, f);
                std::array<double, BandAnalyser::numBands> pb {}, pa {};
                for (int b = 0; b < BandAnalyser::numBands; ++b)
                {
                    pb[(size_t) b] = tb.bandPower (b);
                    pa[(size_t) b] = ta.bandPower (b);
                }
                before.update (pb, &fv);
                after.update (pa, &fv);
                if (fv.voiced < 192)
                    continue;
                for (int b = 0; b < BandAnalyser::numBands; ++b)
                    if (before.coverDb (b) > maskFromDb && before.vocalDb (b) > CutCurve::vocalFloorDb)
                    {
                        ++covered;
                        opened += before.coverDb (b) - after.coverDb (b);
                        cleared += after.coverDb (b) <= maskFromDb ? 1 : 0;
                    }
            }
            double sungIn = 0.0, sungOut = 0.0;
            for (const auto& [from, to] : p.sung)
            {
                sungIn += std::pow (10.0, rmsDb (midIn, from, to) / 10.0) * (double) (to - from);
                sungOut += std::pow (10.0, rmsDb (midOut, from, to) / 10.0) * (double) (to - from);
            }
            const double sungDrop = toDb (sungIn) - toDb (sungOut);
            const double allDrop = 0.5 * (rmsDb (in.l) + rmsDb (in.r)) - 0.5 * (rmsDb (out.l) + rmsDb (out.r));
            const double mean = opened / std::max (1LL, covered);
            note ("ROOM " + str (100.0 * room, 0) + " %: the vocal's covered bands open up " + str (mean, 2) + " dB on average, "
                  + str (100.0 * (double) cleared / std::max (1LL, covered), 1) + " % come clear; the track "
                  + str (sungDrop, 2) + " dB quieter while the vocal sings, " + str (allDrop, 2) + " dB over all");
            if (room == 0.5f)
            {
                expect (mean > 1.2, "the covered bands hardly open up");
                expect (sungDrop > 0.3 && sungDrop < 2.5, "the track's loudness changes " + str (sungDrop, 2) + " dB");
            }
        }
    } });

    t.push_back ({ "cpu.carve", [] {
        // 20 s of a wide synth under a singing phrase (cutting most of the time), stereo, blocks of 512 samples at 48 kHz
        // and 1024 at 96 kHz: each mode with MID ONLY on (the default) and off. The best of three, the thread raised and
        // a number over its limit measured again at the machine's quiet pace (render/Timing.h). Budget: 1 % of a core
        const xiao::timing::Raised raised;
        const double length = 20.0;
        std::vector<Part> parts;
        for (int k = 0; parts.size() < 120; ++k)
        {
            parts.push_back ({ Part::sung, 0.5, 220.0 * std::pow (2.0, (k % 5) / 12.0), vowelSet[(size_t) k % 4] });
            parts.push_back ({ k % 3 == 0 ? Part::s : Part::gap, 0.12 });
        }
        double worst = 0.0;
        for (const double sr : { 48000.0, 96000.0 })
        {
        const double pace = xiao::timing::slowness();   // for the note: each number also at this computer's quiet pace
        const size_t block = sr > 50000.0 ? 1024 : 512;
        auto p = phrase (parts, sr);
        p.audio.resize ((size_t) (length * sr));
        const TableVocal vocal (p.audio, sr);
        const auto in = wide (length, sr, -12.0);
        Carve c;
        c.prepare (sr);
        std::vector<float> l, r;
        l.reserve (in.l.size());
        r.reserve (in.r.size());
        const auto best = [&] (const CarveParams& params)
        {
            double b = 1.0e9;
            float sink = 0.0f;
            for (int k = 0; k < 3; ++k)
            {
                l = in.l;
                r = in.r;
                c.setParams (params);
                c.reset();
                b = std::min (b, timeOf ([&]
                {
                    for (size_t at = 0; at < l.size(); at += block)
                        c.process (l.data() + at, r.data() + at, (int) std::min<size_t> (block, l.size() - at), (std::int64_t) at, vocal);
                }));
                sink += l[1000];
            }
            (void) sink;
            return 100.0 * b / length;
        };
        std::string line;
        for (const auto mode : { Mode::linear, Mode::zeroLatency })
            for (const bool mid : { true, false })
            {
                CarveParams params;
                params.mode = mode;
                params.midOnly = mid;
                const double cost = xiao::timing::confirmed ([&] { return best (params); }, 1.0);
                worst = std::max (worst, cost);
                line += std::string (mode == Mode::linear ? "LINEAR" : "ZERO LATENCY") + (mid ? " " : " both sides ") + str (cost, 3)
                        + " % (" + str (cost / pace, 3) + "); ";
            }
        note ("20 s, stereo, " + str (sr / 1000.0, 0) + " kHz, best of three, % of one core (at the quiet pace, the machine "
              + str (pace, 2) + " times slower now): " + line);
        }
        expect (worst < 1.0, "the carve is too slow");
    } });

    t.push_back ({ "bench.bells", [] {
        // Not a test (ctest does not run it): what ZERO LATENCY's parts cost, at 48 and 96 kHz: the fit once a hop (a curve
        // of a few cuts that moves), and the bells on the mid sample by sample
        const xiao::timing::Raised raised;
        for (const double sr : { 48000.0, 96000.0 })
        {
            BellCarve bc;
            bc.prepare (sr);
            const int hop = vocalmap::hopFor (sr);
            const int hops = (int) (20.0 * sr / hop);
            std::vector<std::array<float, BandAnalyser::numBands>> curves ((size_t) 64);
            for (size_t k = 0; k < curves.size(); ++k)
                for (int b = 0; b < BandAnalyser::numBands; ++b)
                {
                    const double x = (double) b - 20.0 - 6.0 * std::sin (0.2 * (double) k);
                    curves[k][(size_t) b] = (float) (3.5 * std::exp (-0.5 * x * x / 4.0) + 2.0 * std::exp (-0.5 * (b - 34.0) * (b - 34.0) / 2.0)
                                                     + 1.5 * std::exp (-0.5 * (b - 8.0) * (b - 8.0) / 3.0));
                }
            double steerBest = 1.0e9, runBest = 1.0e9;
            float sink = 0.0f;
            for (int rep = 0; rep < 3; ++rep)
            {
                bc.reset();
                steerBest = std::min (steerBest, timeOf ([&] {
                    for (int h = 0; h < hops; ++h)
                        bc.steer (curves[(size_t) h % curves.size()]);
                }));
                bc.reset();
                runBest = std::min (runBest, timeOf ([&] {
                    for (int h = 0; h < hops; ++h)
                    {
                        bc.steer (curves[(size_t) h % curves.size()]);
                        for (int i = 0; i < hop; ++i)
                        {
                            float x[3] { 0.1f * (float) ((i * 7919) % 101 - 50) / 50.0f, 0.0f, 0.0f };
                            const bool run[3] { true, false, false };
                            bc.process (x, run);
                            sink += x[0];
                        }
                    }
                }));
            }
            (void) sink;
            note (str (sr / 1000.0, 0) + " kHz, 20 s: the fit " + str (100.0 * steerBest / 20.0, 3) + " % of one core; the fit and the bells on the mid "
                  + str (100.0 * runBest / 20.0, 3) + " %");
        }
    } });

    t.push_back ({ "bench.fft", [] {
        // Not a test (ctest does not run it): what one transform costs
        const xiao::timing::Raised raised;
        for (const int n : { 512, 1024, 2048, 4096 })
        {
            RealFft f;
            f.prepare (n);
            std::vector<float> x ((size_t) n, 0.1f), re ((size_t) n / 2 + 1), im ((size_t) n / 2 + 1), work ((size_t) n);
            const int reps = 4000000 / n;
            double best = 1.0e9;
            for (int k = 0; k < 5; ++k)
                best = std::min (best, timeOf ([&] {
                    for (int r = 0; r < reps; ++r)
                    {
                        x[0] = (float) r;
                        f.forward (x.data(), re.data(), im.data(), work.data());
                    }
                }));
            note ("real " + std::to_string (n) + ": " + str (1.0e6 * best / reps, 2) + " us");
        }
    } });

    // The curve: where it cuts ----------------------------------------------------------------------------------------
    t.push_back ({ "where.vowels", [] {
        // Four vowels over the synth at the same level: each is cut into while it sings, and only near where it is covered
        const auto p = phrase (vowels());
        const auto track = synth ((double) p.audio.size() / rate + 0.1, rate, -18.0);
        const auto r = runCurve (p.audio, track, {});
        double least = 1.0e9, most = 0.0;
        int strays = 0, looked = 0;
        for (const auto& [from, to] : p.sung)
        {
            double sum = 0.0;
            int n = 0;
            for (size_t h = r.hopAt (from) + 16; h < r.hopAt (to); ++h)   // from 85 ms in (the long window full)
            {
                sum += deepest (r.cut[h]);
                most = std::max (most, (double) deepest (r.cut[h]));
                ++n;
                // Every band it wants to cut lies within two bands (the smoothing) of one where the vocal is covered
                for (int b = 0; b < BandAnalyser::numBands; ++b)
                {
                    if (r.want[h][(size_t) b] < 0.05f)
                        continue;
                    ++looked;
                    bool near = false;
                    for (int j = std::max (0, b - 2); j <= std::min (BandAnalyser::numBands - 1, b + 2); ++j)
                        near = near || (r.cover[h][(size_t) j] > CutCurve::coverFromDb && r.vocal[h][(size_t) j] > CutCurve::vocalFloorDb);
                    strays += near ? 0 : 1;
                }
            }
            least = std::min (least, sum / std::max (1, n));
        }
        note ("vowels over the synth at the same level, ROOM 50 %: the deepest cut " + str (least, 2) + " dB on average in the "
              + "least cut vowel, " + str (most, 2) + " dB at most; " + std::to_string (strays) + " of "
              + std::to_string (looked) + " bands wanted away from a covered band");
        expect (least > 1.5, "a vowel is hardly cut: " + str (least, 2) + " dB");
        expect (most <= 4.0 + 1.0e-3, "ROOM 50 % cut " + str (most, 2) + " dB");
        expect (strays == 0, std::to_string (strays) + " bands cut away from where the vocal is covered");
    } });

    t.push_back ({ "where.never", [] {
        // s's and breaths alone (half a second of silence around each) over the synth: nothing at all, to the bit
        const auto p = phrase ({ { Part::gap, 0.4 }, { Part::s, 0.3, 0, nullptr, -22.0, 4500.0 }, { Part::gap, 0.5 },
                                 { Part::s, 0.3, 0, nullptr, -16.0, 6500.0 }, { Part::gap, 0.5 },
                                 { Part::s, 0.3, 0, nullptr, -22.0, 9000.0 }, { Part::gap, 0.5 },
                                 { Part::breathing, 0.4, 0, nullptr, -24.0 }, { Part::gap, 0.5 },
                                 { Part::breathing, 0.4, 0, nullptr, -36.0 }, { Part::gap, 0.5 } });
        const auto track = synth ((double) p.audio.size() / rate + 0.1, rate, -18.0);
        for (const float room : { 0.5f, 1.0f })
        {
            CurveSettings s;
            s.room = room;
            const auto r = runCurve (p.audio, track, s);
            float most = 0.0f;
            int voiced = 0;
            for (size_t h = 0; h < r.cut.size(); ++h)
            {
                most = std::max (most, deepest (r.cut[h]));
                voiced = std::max (voiced, r.voiced[h]);
            }
            note ("ROOM " + str (100.0 * room, 0) + " %: the deepest cut on s's and breaths " + str (most, 3)
                  + " dB; the most voiced they read " + std::to_string (voiced) + "/255");
            expect (most == 0.0f, "an s or a breath is cut " + str (most, 3) + " dB");
        }
    } });

    t.push_back ({ "where.esses", [] {
        // Between vowels an s or a breath wants nothing: the cut only lets go while it lasts
        const auto p = phrase ({ { Part::gap, 0.3 }, { Part::sung, 0.6, 220.0, &vowelA }, { Part::s, 0.3, 0, nullptr, -20.0 },
                                 { Part::sung, 0.6, 262.0, &vowelE }, { Part::breathing, 0.3, 0, nullptr, -26.0 },
                                 { Part::sung, 0.6, 196.0, &vowelO }, { Part::gap, 1.0 } });
        const auto track = synth ((double) p.audio.size() / rate + 0.1, rate, -18.0);
        const auto r = runCurve (p.audio, track, {});
        float wanted = 0.0f;
        int rises = 0;
        for (const auto& [from, to] : p.noisy)
            for (size_t h = r.hopAt (from) + 12; h < r.hopAt (to); ++h)   // from 64 ms in (the 43 ms window past the vowel)
            {
                wanted = std::max (wanted, deepest (r.want[h]));
                for (int b = 0; b < BandAnalyser::numBands; ++b)
                    rises += r.cut[h][(size_t) b] > r.cut[h - 1][(size_t) b] + 1.0e-6f ? 1 : 0;
            }
        note ("during the s and the breath between vowels: at most " + str (wanted, 3) + " dB wanted, "
              + std::to_string (rises) + " band-hops rising");
        expect (wanted == 0.0f && rises == 0, "the cut follows an s or a breath");
    } });

    t.push_back ({ "where.glide", [] {
        // After the last vowel the cut glides back to nothing, sooner at a faster SPEED
        const auto p = phrase (vowels (-18.0, 3.5));
        const auto track = synth ((double) p.audio.size() / rate + 0.1, rate, -18.0);
        for (const float speed : { 0.5f, 1.0f, 0.0f })
        {
            CurveSettings s;
            s.speed = speed;
            const auto r = runCurve (p.audio, track, s);
            const size_t last = r.hopAt (p.sung.back().second);
            size_t zero = r.cut.size();
            for (size_t h = last; h < r.cut.size(); ++h)
                if (deepest (r.cut[h]) == 0.0f)
                {
                    zero = h;
                    break;
                }
            const double after = (double) (zero - last) * r.hop / rate;
            note ("SPEED " + str (100.0 * speed, 0) + " %: back to nothing " + str (1000.0 * after, 0) + " ms after the vowel");
            expect (zero < r.cut.size(), "the cut does not go back to nothing");
            for (size_t h = zero; h < r.cut.size(); ++h)
                expect (deepest (r.cut[h]) == 0.0f, "a cut comes back with no vocal");
            if (speed == 0.5f)
                expect (after < 1.3, "too slow back: " + str (after, 2) + " s");
            if (speed == 0.0f)
                expect (after < 3.0, "too slow back at SPEED 0: " + str (after, 2) + " s");
            if (speed == 1.0f)
                expect (after < 0.6, "too slow back at SPEED 100 %: " + str (after, 2) + " s");
        }
    } });

    t.push_back ({ "where.gaps", [] {
        // Nothing taken in the gaps (Curve.h, step 7): once the vocal has not sung for gapHoldMs the cut lets go over
        // gapReleaseMs; a consonant's short gap inside a word is held
        std::vector<Part> parts { { Part::gap, 0.2 } };
        const Vowel* set[] { &vowelA, &vowelO, &vowelE };
        parts.push_back ({ Part::sung, 0.6, 220.0, set[0] });
        parts.push_back ({ Part::gap, 0.03 });
        parts.push_back ({ Part::sung, 0.6, 247.0, set[1] });
        parts.push_back ({ Part::gap, 0.4 });
        parts.push_back ({ Part::sung, 0.6, 262.0, set[2] });
        parts.push_back ({ Part::gap, 0.5 });
        const auto p = phrase (parts);
        const auto track = synth ((double) p.audio.size() / rate + 0.1, rate, -18.0);
        const auto r = runCurve (p.audio, track, {});
        // The short gap: the least of the deepest cut across it, against the deepest just before it
        const size_t shortFrom = r.hopAt (p.sung[0].second), shortTo = r.hopAt (p.sung[1].first) + 8;
        const float before = deepest (r.cut[shortFrom]);
        float least = before;
        for (size_t h = shortFrom; h < shortTo; ++h)
            least = std::max (0.0f, std::min (least, deepest (r.cut[h])));
        // The long gap: the deepest 150 ms after the vowel's end, against the deepest at its end
        const size_t longFrom = r.hopAt (p.sung[1].second), late = longFrom + (size_t) std::lround (0.15 * rate / r.hop);
        const float atEnd = deepest (r.cut[longFrom]), after = deepest (r.cut[late]);
        note ("a 30 ms gap inside a word: the cut " + str (before, 2) + " dB before it, at least " + str (least, 2)
              + " dB across it; a 400 ms gap: " + str (atEnd, 2) + " dB at the vowel's end, " + str (after, 2) + " dB 150 ms later");
        expect (before > 1.0f && atEnd > 1.0f, "the vowels are hardly cut");
        expect (least > 0.5f * before, "a consonant's gap lets the cut go");
        expect (after < 0.1f * atEnd, "the cut stays in a gap");
    } });

    t.push_back ({ "where.uncovered", [] {
        // The vocal well over a quiet track, or no vocal frame at all: nothing
        const auto p = phrase (vowels());
        const auto quiet = synth ((double) p.audio.size() / rate + 0.1, rate, -75.0);
        const auto loud = synth ((double) p.audio.size() / rate + 0.1, rate, -12.0);
        float most = 0.0f, none = 0.0f;
        const auto a = runCurve (p.audio, quiet, {});
        const auto b = runCurve (p.audio, loud, {}, rate, false);
        for (const auto& c : a.cut)
            most = std::max (most, deepest (c));
        for (const auto& c : b.cut)
            none = std::max (none, deepest (c));
        note ("the synth 57 dB under the vocal: at most " + str (most, 3) + " dB; no vocal frames: " + str (none, 3) + " dB");
        expect (most == 0.0f && none == 0.0f, "it cuts where the vocal is not covered, or with no vocal");
    } });

    t.push_back ({ "where.proportion", [] {
        // The louder the track up to the vocal's level, the deeper; louder still (past the payoff, Curve.h), at least the
        // floor's share of that; never past ROOM's ceiling; ROOM 0 nothing
        const auto p = phrase (vowels());
        std::string line;
        double last = -1.0, most = 0.0;
        bool rising = true, held = true;
        for (const double level : { -42.0, -33.0, -27.0, -21.0, -15.0, -9.0 })
        {
            const auto track = synth ((double) p.audio.size() / rate + 0.1, rate, level);
            const auto r = runCurve (p.audio, track, {});
            double sum = 0.0;
            int n = 0;
            for (const auto& [from, to] : p.sung)
                for (size_t h = r.hopAt (from) + 16; h < r.hopAt (to); ++h, ++n)
                    sum += deepest (r.cut[h]);
            const double mean = sum / std::max (1, n);
            line += str (level, 0) + " dBFS: " + str (mean, 2) + " dB; ";
            if (level <= -21.0)
                rising = rising && mean >= last - 0.05;   // at the ceiling it stays (tanh)
            else
                held = held && mean >= CutCurve::tuned.payoffFloor * most;
            last = mean;
            most = std::max (most, mean);
        }
        note ("the deepest cut while singing, the synth at: " + line);
        expect (rising, "a louder track is cut less, up to the vocal's level");
        expect (held, "a track burying the vocal is cut less than the floor's share");
        const auto track = synth ((double) p.audio.size() / rate + 0.1, rate, -6.0);
        for (const float room : { 0.0f, 0.25f, 0.5f, 1.0f })
        {
            CurveSettings s;
            s.room = room;
            const auto r = runCurve (p.audio, track, s);
            float deepestCut = 0.0f;
            for (const auto& c : r.cut)
                deepestCut = std::max (deepestCut, deepest (c));
            const float ceiling = 12.0f * std::pow (room, CutCurve::roomExponent);
            note ("ROOM " + str (100.0 * room, 0) + " %, the synth 12 dB over the vocal: the deepest " + str (deepestCut, 2)
                  + " dB (its ceiling " + str (ceiling, 2) + ")");
            expect (deepestCut <= ceiling + 1.0e-3f && (room > 0.0f || deepestCut == 0.0f), "ROOM's ceiling is passed");
            expect (room == 0.0f || deepestCut > 0.9f * CutCurve::tuned.payoffFloor * ceiling, "ROOM " + str (room, 2) + " hardly cuts a buried vocal");
        }
    } });

    t.push_back ({ "curve.focus", [] {
        const auto p = phrase (vowels());
        const auto track = synth ((double) p.audio.size() / rate + 0.1, rate, -12.0);
        for (const auto focus : { Focus::body, Focus::presence, Focus::air })
        {
            CurveSettings s;
            s.focus = focus;
            s.room = 1.0f;
            const auto r = runCurve (p.audio, track, s);
            float inside = 0.0f, outside = 0.0f;
            for (const auto& w : r.want)
                for (int b = 0; b < BandAnalyser::numBands; ++b)
                {
                    // FOCUS's own band, its soft edges and the smoothing's two bands
                    bool near = false;
                    for (int j = std::max (0, b - 2); j <= std::min (BandAnalyser::numBands - 1, b + 2); ++j)
                        near = near || CutCurve::focusWeight (focus, BandAnalyser::centreHz (j)) > 0.0f;
                    (near ? inside : outside) = std::max (near ? inside : outside, w[(size_t) b]);
                }
            const char* name = focus == Focus::body ? "BODY" : (focus == Focus::presence ? "PRESENCE" : "AIR");
            note (std::string (name) + ": " + str (inside, 2) + " dB wanted at most inside, " + str (outside, 3) + " outside");
            expect (inside > 1.0f, std::string (name) + " hardly cuts");
            expect (outside == 0.0f, std::string (name) + " cuts outside its range");
        }
    } });

    t.push_back ({ "curve.listen", [] {
        // LISTEN EQ: a high-pass at 1 kHz on what it listens to leaves the low bands alone, a low-pass at 3 kHz the top
        const auto p = phrase (vowels());
        const auto track = synth ((double) p.audio.size() / rate + 0.1, rate, -12.0);
        const auto most = [] (const CurveRun& r, double from, double to)
        {
            float m = 0.0f;
            for (const auto& c : r.cut)
                for (int b = 0; b < BandAnalyser::numBands; ++b)
                    if (BandAnalyser::centreHz (b) >= from && BandAnalyser::centreHz (b) < to)
                        m = std::max (m, c[(size_t) b]);
            return m;
        };
        const auto plain = runCurve (p.audio, track, {});
        CurveSettings high, low;
        high.listenLowHz = 1000.0f;
        low.listenHighHz = 3000.0f;
        const auto a = runCurve (p.audio, track, high), b = runCurve (p.audio, track, low);
        note ("under 300 Hz: " + str (most (plain, 0, 300), 2) + " dB, with the 1 kHz high-pass " + str (most (a, 0, 300), 2)
              + " dB; over 8 kHz: " + str (most (plain, 8000, 20000), 2) + " dB, with the 3 kHz low-pass "
              + str (most (b, 8000, 20000), 2) + " dB");
        expect (most (plain, 0, 300) > 1.0f && most (plain, 8000, 20000) > 0.5f, "the synth does not cover the vocal's ends");
        expect (most (a, 0, 300) < 0.25f * most (plain, 0, 300), "the high-pass does not leave the lows alone");
        expect (most (b, 8000, 20000) < 0.25f * most (plain, 8000, 20000), "the low-pass does not leave the top alone");
    } });

    t.push_back ({ "curve.speed", [] {
        // SPEED: how fast a cut comes in at a vowel's start and goes at its end
        const auto p = phrase (vowels (-18.0, 3.5));
        const auto track = synth ((double) p.audio.size() / rate + 0.1, rate, -18.0);
        std::string line;
        double lastIn = 1.0e9, lastOut = 1.0e9;
        for (const float speed : { 0.0f, 0.5f, 1.0f })
        {
            CurveSettings s;
            s.speed = speed;
            const auto r = runCurve (p.audio, track, s);
            double in = 0.0, out = 0.0;
            for (const auto& [from, to] : p.sung)
            {
                const size_t a = r.hopAt (from), z = r.hopAt (to);
                double plateau = 0.0;
                for (size_t h = (a + z) / 2; h < z; ++h)
                    plateau += deepest (r.cut[h]) / (double) (z - (a + z) / 2);
                size_t h = a;
                while (h < z && deepest (r.cut[h]) < 0.9 * plateau)
                    ++h;
                in += (double) (h - a) * r.hop / rate / 4.0;
                if (to != p.sung.back().second)
                    continue;
                h = z;
                while (h < r.cut.size() && deepest (r.cut[h]) > 0.1 * deepest (r.cut[z]))
                    ++h;
                out = (double) (h - z) * r.hop / rate;
            }
            line += "SPEED " + str (100.0 * speed, 0) + " %: in " + str (1000.0 * in, 0) + " ms, out " + str (1000.0 * out, 0) + " ms; ";
            expect (in <= lastIn && out < lastOut, "a faster SPEED is not faster");
            lastIn = in;
            lastOut = out;
        }
        note ("to 90 % of the cut from a vowel's start (four vowels' mean), to 10 % after the last one's end: " + line);
    } });

    // The carve: both modes ------------------------------------------------------------------------------------------
    t.push_back ({ "passthrough.exact", [] {
        // ROOM 0, or no vocal, or a vocal nothing covers: the input to the bit, in LINEAR exactly latency() late
        const auto p = phrase (vowels());
        const double seconds = (double) p.audio.size() / rate;
        const TableVocal vocal (p.audio, rate);
        const NoVocal none;
        const auto loud = wide (seconds, rate, -12.0), quiet = wide (seconds, rate, -80.0);
        int checked = 0;
        for (const auto mode : { Mode::linear, Mode::zeroLatency })
            for (const bool mid : { true, false })
                for (int k = 0; k < 3; ++k)
                {
                    CarveParams c;
                    c.mode = mode;
                    c.midOnly = mid;
                    c.room = k == 0 ? 0.0f : (k == 1 ? 0.5f : 1.0f);
                    const auto& in = k == 2 ? quiet : loud;
                    const VocalSource& v = k == 1 ? (const VocalSource&) none : (const VocalSource&) vocal;
                    const auto out = carve (in, v, c, rate, 512, false);
                    const int latency = Carve::latencyFor (mode, rate);
                    for (size_t i = 0; i < out.l.size(); ++i)
                    {
                        const float wantL = i < (size_t) latency ? 0.0f : in.l[i - (size_t) latency];
                        const float wantR = i < (size_t) latency ? 0.0f : in.r[i - (size_t) latency];
                        expect (out.l[i] == wantL && out.r[i] == wantR,
                                std::string (mode == Mode::linear ? "LINEAR" : "ZERO LATENCY") + (k == 0 ? ", ROOM 0" : (k == 1 ? ", no vocal" : ", nothing covered"))
                                    + ": sample " + std::to_string (i) + " is not the input " + std::to_string (latency) + " samples before");
                    }
                    ++checked;
                }
        // Mono (no right channel) the same
        CarveParams c;
        c.room = 0.0f;
        Carve m;
        m.prepare (rate);
        m.setParams (c);
        m.reset();
        auto x = loud.l;
        m.process (x.data(), nullptr, (int) x.size(), 0, vocal);
        for (size_t i = 2048; i < x.size(); ++i)
            expect (x[i] == loud.l[i - 2048], "mono, ROOM 0: not the input 2048 samples before");
        note (std::to_string (checked) + " runs (both modes, MID ONLY on and off; ROOM 0, no vocal, nothing covered) and a mono"
              + " one: the input to the bit, LINEAR 2048 samples late at 48 kHz");
    } });

    t.push_back ({ "latency.impulse", [] {
        // A held vowel over a loud track, so the carve cuts all along; a small impulse added to the track: where it comes out
        // (the difference with and without it) is the latency the carve has, against the one it reports
        for (const double sr : { 44100.0, 48000.0, 96000.0 })
        {
            const auto v = toFloat (vowel (220.0, 1.6, vowelA, sr, -18.0));
            const TableVocal vocal (v, sr);
            const auto track = synth (1.6, sr, -12.0);
            auto with = track;
            const size_t at = (size_t) (1.0 * sr);
            with[at] += 0.001f;
            for (const auto mode : { Mode::linear, Mode::zeroLatency })
            {
                CarveParams c;
                c.mode = mode;
                c.room = 1.0f;
                const auto a = carve (dual (track), vocal, c, sr, 512, false);
                const auto b = carve (dual (with), vocal, c, sr, 512, false);
                size_t peak = 0;
                double top = 0.0;
                for (size_t i = 0; i < a.l.size(); ++i)
                    if (std::abs ((double) b.l[i] - a.l[i]) > top)
                    {
                        top = std::abs ((double) b.l[i] - a.l[i]);
                        peak = i;
                    }
                const int reported = Carve::latencyFor (mode, sr);
                Carve probe;
                probe.prepare (sr);
                probe.setParams (c);
                note (str (sr / 1000.0, 1) + " kHz " + (mode == Mode::linear ? "LINEAR" : "ZERO LATENCY") + ": the impulse comes out "
                      + std::to_string ((long long) peak - (long long) at) + " samples late, reported " + std::to_string (probe.latency())
                      + " (its peak " + str (top / 0.001, 3) + " of itself)");
                expect ((long long) peak - (long long) at == reported && probe.latency() == reported, "the latency reported is not the latency");
            }
        }
    } });

    t.push_back ({ "modes.linear", [] {
        // LINEAR takes off what the curve says, band by band, while the vocal sings. The track is pink noise, which fills
        // each band evenly (a saw's lone harmonic in a narrow low band reads the gain where it happens to lie)
        const auto p = phrase (vowels());
        const double seconds = (double) p.audio.size() / rate;
        auto noise = pink (seconds, rate, 31);
        normalise (noise, -12.0);
        const auto track = toFloat (noise);
        const TableVocal vocal (p.audio, rate);
        CarveParams c;
        c.room = 1.0f;
        const auto out = carve (dual (track), vocal, c);
        const auto loss = bandLoss (track, out.l, p.sung);
        CurveSettings s;
        s.room = 1.0f;
        const auto r = runCurve (p.audio, track, s);
        std::array<double, BandAnalyser::numBands> want {};
        int hops = 0;
        for (size_t h = 0; h < r.cut.size(); ++h)
        {
            bool inside = false;
            for (const auto& [from, to] : p.sung)
                inside = inside || (h * 256 >= from + 4096 && h * 256 + 256 <= to);
            if (! inside)
                continue;
            ++hops;
            for (int b = 0; b < BandAnalyser::numBands; ++b)
                want[(size_t) b] += std::pow (10.0, -r.cut[h][(size_t) b] / 10.0);   // as power, as the loss is read
        }
        double worst = 0.0, sum = 0.0;
        int bands = 0;
        for (int b = 0; b < BandAnalyser::numBands; ++b)
        {
            const double w = -toDb (want[(size_t) b] / std::max (1, hops));
            if (w < 1.0)
                continue;
            ++bands;
            sum += loss[(size_t) b] - w;
            worst = std::max (worst, std::abs (loss[(size_t) b] - w));
            if (std::abs (loss[(size_t) b] - w) > 1.0)
                note ("  band " + std::to_string (b) + ", " + str (BandAnalyser::centreHz (b), 0) + " Hz: the curve " + str (w, 2)
                      + " dB, taken off " + str (loss[(size_t) b], 2) + " dB");
        }
        const auto gaps = bandLoss (track, out.l, Ranges { { p.sung.back().second + 48000, p.audio.size() } });
        double still = 0.0;
        for (const double g : gaps)
            still = std::max (still, std::abs (g));
        note ("ROOM 100 %, " + std::to_string (bands) + " bands cut 1 dB or more while singing: what comes off is the curve "
              + str (sum / std::max (1, bands), 2) + " dB on average, at most " + str (worst, 2) + " dB off; a second after the "
              + "last vowel " + str (still, 3) + " dB");
        expect (bands > 10 && std::abs (sum / bands) < 0.75 && worst < 2.0, "LINEAR does not take off what the curve says");
        expect (still < 0.01, "LINEAR still cuts after the vocal");
    } });

    t.push_back ({ "modes.zero", [] {
        // ZERO LATENCY's bells draw the curve: their response against it at the bands' centres, hop by hop, while cutting
        const auto p = phrase (vowels());
        const double seconds = (double) p.audio.size() / rate;
        const auto track = synth (seconds, rate, -12.0);
        const TableVocal vocal (p.audio, rate);
        CarveParams c;
        c.mode = Mode::zeroLatency;
        c.room = 1.0f;
        Carve z;
        z.prepare (rate);
        z.setParams (c);
        z.reset();
        auto l = track, r = track;
        double err = 0.0, deep = 0.0, over = 0.0, deepestMade = 0.0;
        long long n = 0;
        int most = 0;
        std::array<float, 2> recent {};   // the curve's deepest the last two hops: the bells follow it a hop late
        for (size_t at = 0; at + 256 <= l.size(); at += 256)
        {
            z.process (l.data() + at, r.data() + at, 256, (std::int64_t) at, vocal);
            // The bells together never cut deeper than the curve's deepest band was (Bells.cpp: the fit's guard, slots
            // not swept far at depth), but for a glide's moment: by 0.5 dB or a tenth of the depth, whichever is more
            float made = 0.0f;
            for (int b = 0; b < BandAnalyser::numBands; ++b)
                made = std::max (made, -z.bells().responseDb (BandAnalyser::centreHz (b)));
            const float now = z.curve().deepestDb(), was = std::max ({ now, recent[0], recent[1] });
            recent = { now, recent[0] };
            over = std::max (over, (double) (made - was - std::max (0.0f, 0.1f * was - 0.5f)));
            deepestMade = std::max (deepestMade, (double) made);
            if (z.curve().deepestDb() < 1.0f)
                continue;
            int on = 0;
            for (int i = 0; i < BellCarve::maxBells; ++i)
                on += z.bells().bell (i).db < 0.0f ? 1 : 0;
            most = std::max (most, on);
            for (int b = 0; b < BandAnalyser::numBands; ++b)
            {
                const double want = z.curve().cutDb (b), got = -z.bells().responseDb (BandAnalyser::centreHz (b));
                err += (got - want) * (got - want);
                deep += want * want;
                ++n;
            }
        }
        const double rmsErr = std::sqrt (err / std::max (1LL, n)), rmsCut = std::sqrt (deep / std::max (1LL, n));
        const auto loss = bandLoss (track, l, p.sung);
        double mean = 0.0;
        for (const double x : loss)
            mean += x / BandAnalyser::numBands;
        note ("ROOM 100 %: the bells' response against the curve, rms over the bands while cutting: " + str (rmsErr, 2)
              + " dB off a curve of " + str (rmsCut, 2) + " dB rms; up to " + std::to_string (most) + " bells at once; "
              + str (mean, 2) + " dB off the track while singing, on average over the bands; at most " + str (over, 2)
              + " dB deeper than the curve's deepest of the last two hops (past a tenth of it); the deepest they cut "
              + str (deepestMade, 2) + " dB (RANGE 12)");
        expect (rmsErr < 0.5 * rmsCut, "the bells do not follow the curve");
        // E6: a bell deepens over 6 ms and a deep one glides at most 0.2 octave, so a hill handed from one bell to
        // another dips no deeper than the curve (E4's bells: 0.39 dB here; E6's: 0.14)
        expect (over < 0.25, "the bells cut deeper than the curve");
        expect (deepestMade < 12.5, "the bells cut past RANGE at ROOM 100 %");
        expect (mean > 0.5, "ZERO LATENCY hardly cuts");
    } });

    t.push_back ({ "modes.midonly", [] {
        // MID ONLY: the side passes as it is; off, the sides are carved too
        const auto p = phrase (vowels());
        const double seconds = (double) p.audio.size() / rate;
        const auto in = wide (seconds, rate, -12.0);
        const TableVocal vocal (p.audio, rate);
        std::vector<float> sideIn (in.l.size());
        for (size_t i = 0; i < sideIn.size(); ++i)
            sideIn[i] = in.l[i] - in.r[i];
        for (const auto mode : { Mode::linear, Mode::zeroLatency })
        {
            const char* name = mode == Mode::linear ? "LINEAR" : "ZERO LATENCY";
            for (const bool mid : { true, false })
            {
                CarveParams c;
                c.mode = mode;
                c.midOnly = mid;
                c.room = 1.0f;
                const auto out = carve (in, vocal, c);
                std::vector<float> side (out.l.size());
                double off = 0.0;
                for (size_t i = 0; i < side.size(); ++i)
                {
                    side[i] = out.l[i] - out.r[i];
                    off = std::max (off, std::abs ((double) side[i] - sideIn[i]));
                }
                const auto loss = bandLoss (sideIn, side, p.sung);
                const double most = *std::max_element (loss.begin(), loss.end());
                note (std::string (name) + (mid ? ", MID ONLY: " : ", both sides: ") + "the side at most " + str (off, 7)
                      + " off the input's, its deepest band loss " + str (most, 2) + " dB");
                if (mid)
                    expect (off < 1.0e-5, std::string (name) + ": MID ONLY changes the side");
                else
                    expect (most > 1.0, std::string (name) + ": with MID ONLY off the side is not carved");
            }
        }
    } });

    t.push_back ({ "modes.switch", [] {
        // MODE, BYPASS, DELTA and MID ONLY switched while it cuts: crossfades, no clicks. A click is a step: the output's
        // largest second difference near a switch against the unswitched outputs' own
        const double seconds = 4.0;
        const auto v = toFloat (vowel (220.0, seconds, vowelA, rate, -24.0));
        const TableVocal vocal (v, rate);
        std::vector<float> smooth ((size_t) (seconds * rate));
        for (size_t i = 0; i < smooth.size(); ++i)
        {
            const double t = (double) i / rate;
            smooth[i] = (float) (0.12 * (std::sin (2.0 * pi * 150.0 * t) + std::sin (2.0 * pi * 223.0 * t + 1.0)
                                         + std::sin (2.0 * pi * 331.0 * t + 2.0) + std::sin (2.0 * pi * 447.0 * t + 0.5)));
        }
        const Stereo in { smooth, smooth };
        // Settled references: every setting's own roughness
        double settled = 0.0;
        for (const auto mode : { Mode::linear, Mode::zeroLatency })
            for (const bool d : { false, true })
            {
                CarveParams c;
                c.room = 1.0f;
                c.mode = mode;
                c.delta = d;
                const auto out = carve (in, vocal, c, rate, 512, false);
                settled = std::max (settled, roughest (out.l, (size_t) rate, out.l.size()));
            }
        settled = std::max (settled, roughest (smooth, 0, smooth.size()));
        struct Change
        {
            double at;
            CarveParams to;
        };
        CarveParams base;
        base.room = 1.0f;
        std::vector<Change> changes;
        auto p = base;
        p.mode = Mode::zeroLatency;   changes.push_back ({ 1.0, p });
        p.bypass = true;              changes.push_back ({ 1.4, p });
        p.bypass = false;             changes.push_back ({ 1.8, p });
        p.mode = Mode::linear;        changes.push_back ({ 2.2, p });
        p.delta = true;               changes.push_back ({ 2.6, p });
        p.delta = false;              changes.push_back ({ 2.9, p });
        p.midOnly = false;            changes.push_back ({ 3.2, p });
        p.bypass = true;              changes.push_back ({ 3.5, p });
        p.bypass = false;             changes.push_back ({ 3.7, p });
        Carve c;
        c.prepare (rate);
        c.setParams (base);
        c.reset();
        auto l = smooth, r = smooth;
        size_t next = 0;
        for (size_t at = 0; at < l.size(); at += 256)
        {
            if (next < changes.size() && (double) at / rate >= changes[next].at)
                c.setParams (changes[next++].to);
            c.process (l.data() + at, r.data() + at, (int) std::min<size_t> (256, l.size() - at), (std::int64_t) at, vocal);
        }
        double worst = 0.0;
        for (const auto& ch : changes)
        {
            const auto from = (size_t) (ch.at * rate);
            worst = std::max (worst, roughest (l, from - 512, from + (size_t) (0.1 * rate)));
        }
        note ("the largest second difference around nine switches " + str (worst, 5) + ", settled " + str (settled, 5));
        expect (worst < 1.5 * settled + 1.0e-4, "a switch clicks");
    } });

    // NOTES (E6, Notes.h) ------------------------------------------------------------------------------------------------
    t.push_back ({ "notes.where", [] {
        // A held note (A3, 220 Hz, TUNE's pitch in its frames) over pink noise, which fills every bin: with NOTES on, the
        // track loses more right on f0 and its first three overtones, about as deep again as the curve cuts there, and
        // hardly more between them or past the fourth; in both modes. (Between two notes ZERO LATENCY's bells leak a
        // little: a bell's second-order skirt, about 7 % of each neighbour's depth half way; LINEAR's Gaussians none.)
        const std::vector<Part> parts { { Part::gap, 0.3 }, { Part::sung, 2.4, 220.0, &vowelA, -18.0 }, { Part::gap, 0.6 } };
        const auto p = phrase (parts);
        const double seconds = (double) p.audio.size() / rate;
        auto noise = pink (seconds, rate, 41);
        normalise (noise, -12.0);
        const auto track = toFloat (noise);
        TableVocal vocal (p.audio, rate);
        pitch (vocal, parts);
        for (const auto mode : { Mode::linear, Mode::zeroLatency })
        {
            CarveParams c;
            c.mode = mode;
            const auto off = carve (dual (track), vocal, c);
            c.notes = true;
            const auto on = carve (dual (track), vocal, c);
            // What NOTES asked, on average over the sung hops (the carve run again, hop by hop)
            Carve probe;
            probe.prepare (rate);
            probe.setParams (c);
            probe.reset();
            auto l = track, r = track;
            std::array<double, Notes::count> asked {};
            int hops = 0;
            for (size_t at = 0; at + 256 <= l.size(); at += 256)
            {
                probe.process (l.data() + at, r.data() + at, 256, (std::int64_t) at, vocal);
                if (at < p.sung[0].first + 4096 || at + 256 > p.sung[0].second)
                    continue;
                ++hops;
                for (int h = 0; h < Notes::count; ++h)
                {
                    expect (probe.notes().db[(size_t) h] <= 0.0f || std::abs (probe.notes().hz[(size_t) h] - 220.0f * (h + 1)) < 0.01f,
                            "a note's cut is not on its harmonic");
                    asked[(size_t) h] += probe.notes().db[(size_t) h];
                }
            }
            const auto extra = [&] (double hz) { return toDb (powerAt (off.l, hz, p.sung)) - toDb (powerAt (on.l, hz, p.sung)); };
            std::string line;
            int checked = 0;
            for (int h = 1; h <= 6; ++h)
            {
                const double on1 = extra (220.0 * h), between = extra (220.0 * (h + 0.5));
                const double want = h <= Notes::count ? asked[(size_t) h - 1] / std::max (1, hops) : 0.0;
                line += std::to_string (h) + " f0: " + str (on1, 2) + " dB (asked " + str (want, 2) + "), between " + str (between, 2) + "; ";
                if (h <= Notes::count && want >= 1.0)
                {
                    ++checked;
                    expect (on1 > 0.5 * want && on1 < 1.5 * want + 0.5, "NOTES' cut on harmonic " + std::to_string (h) + ": " + str (on1, 2)
                                                                            + " dB for " + str (want, 2) + " asked");
                }
                if (h > Notes::count)
                    expect (std::abs (on1) < 0.3, "NOTES cuts past its fourth harmonic: " + str (on1, 2) + " dB at " + std::to_string (h) + " f0");
                const double neighbours = (h <= Notes::count ? asked[(size_t) h - 1] : 0.0) + (h < Notes::count ? asked[(size_t) h] : 0.0);
                const double allowed = (mode == Mode::linear ? 0.02 : 0.08) * neighbours / std::max (1, hops) + 0.1;
                expect (std::abs (between) < allowed, "NOTES cuts between the harmonics: " + str (between, 2) + " dB at " + str (h + 0.5, 1)
                                                          + " f0 (" + str (allowed, 2) + " allowed)");
            }
            note (std::string (mode == Mode::linear ? "LINEAR" : "ZERO LATENCY") + ", ROOM 50 %, the track's extra loss with NOTES: " + line);
            expect (checked >= 3, "the curve hardly cuts on the harmonics: the test proves nothing");
        }
    } });

    t.push_back ({ "notes.nopitch", [] {
        // No pitch in the frames (TUNE off): NOTES on gives exactly what NOTES off gives, in both modes, MID ONLY on and off
        const auto p = phrase (vowels());
        const double seconds = (double) p.audio.size() / rate;
        const TableVocal vocal (p.audio, rate);
        const auto in = wide (seconds, rate, -12.0);
        int runs = 0;
        for (const auto mode : { Mode::linear, Mode::zeroLatency })
            for (const bool mid : { true, false })
            {
                CarveParams c;
                c.mode = mode;
                c.midOnly = mid;
                c.room = 1.0f;
                const auto off = carve (in, vocal, c);
                c.notes = true;
                const auto on = carve (in, vocal, c);
                expect (on.l == off.l && on.r == off.r, "NOTES with no pitch changes the output");
                expect (rmsDb (off.l) < rmsDb (in.l) - 0.1, "nothing was cut: the test proves nothing");
                ++runs;
            }
        note (std::to_string (runs) + " runs: with no pitch, NOTES on is NOTES off to the bit");
    } });

    t.push_back ({ "notes.passthrough", [] {
        // NOTES on: ROOM 0, no vocal, or a vocal nothing covers give the input to the bit (in LINEAR exactly latency()
        // late), the frames pitched; and NOTES off with pitched frames is the carve as it was (pitch read only by NOTES)
        const auto parts = vowels();
        const auto p = phrase (parts);
        const double seconds = (double) p.audio.size() / rate;
        TableVocal vocal (p.audio, rate);
        const TableVocal plain = vocal;
        pitch (vocal, parts);
        const NoVocal none;
        const auto loud = wide (seconds, rate, -12.0), quiet = wide (seconds, rate, -80.0);
        int checked = 0;
        for (const auto mode : { Mode::linear, Mode::zeroLatency })
        {
            for (int k = 0; k < 3; ++k)
            {
                CarveParams c;
                c.mode = mode;
                c.notes = true;
                c.room = k == 0 ? 0.0f : (k == 1 ? 0.5f : 1.0f);
                const auto& in = k == 2 ? quiet : loud;
                const VocalSource& v = k == 1 ? (const VocalSource&) none : (const VocalSource&) vocal;
                const auto out = carve (in, v, c, rate, 512, false);
                const int latency = Carve::latencyFor (mode, rate);
                for (size_t i = 0; i < out.l.size(); ++i)
                    expect (out.l[i] == (i < (size_t) latency ? 0.0f : in.l[i - (size_t) latency])
                                && out.r[i] == (i < (size_t) latency ? 0.0f : in.r[i - (size_t) latency]),
                            "NOTES on: sample " + std::to_string (i) + " is not the input");
                ++checked;
            }
            CarveParams c;
            c.mode = mode;
            expect (carve (loud, vocal, c).l == carve (loud, plain, c).l, "NOTES off: the pitch changes the output");
        }
        note (std::to_string (checked) + " runs with NOTES on (ROOM 0, no vocal, nothing covered): the input to the bit; NOTES off:"
              " the pitch changes nothing");
    } });

    t.push_back ({ "notes.blocks", [] {
        // NOTES on: the same output whatever the block size, to the bit, in both modes; no allocation while playing
        const auto parts = vowels();
        const auto p = phrase (parts);
        const double seconds = (double) p.audio.size() / rate;
        TableVocal vocal (p.audio, rate);
        pitch (vocal, parts);
        const auto in = wide (seconds, rate, -12.0);
        for (const auto mode : { Mode::linear, Mode::zeroLatency })
        {
            CarveParams c;
            c.mode = mode;
            c.notes = true;
            c.midOnly = mode == Mode::linear;
            const auto ref = carve (in, vocal, c, rate, 512);
            for (const int block : { 1, 37, 256, 4096 })
            {
                const auto out = carve (in, vocal, c, rate, block);
                expect (out.l == ref.l && out.r == ref.r, "NOTES: blocks of " + std::to_string (block) + " give another output");
            }
            Carve z;
            z.prepare (rate);
            z.setParams (c);
            z.reset();
            auto l = in.l, r = in.r;
            const auto before = allocations;
            for (size_t at = 0; at < l.size(); at += 333)
                z.process (l.data() + at, r.data() + at, (int) std::min<size_t> (333, l.size() - at), (std::int64_t) at, vocal);
            const auto made = allocations - before;
            expect (made == 0, std::to_string (made) + " allocations with NOTES while playing");
        }
        note ("blocks of 1, 37, 256, 512 and 4096 the same to the bit with NOTES on, both modes; no allocation");
    } });

    t.push_back ({ "cpu.notes", [] {
        // NOTES on, as cpu.carve: 20 s of a wide synth under a singing phrase with TUNE's pitch in its frames, stereo,
        // blocks of 512 at 48 kHz and 1024 at 96 kHz, each mode with MID ONLY on and off. Budget: the plan's 1 % of a core
        // at 48 kHz; at 96 kHz ZERO LATENCY with both sides and NOTES reads about 1 % (E6), so there 1.2 %
        const xiao::timing::Raised raised;
        const double length = 20.0;
        std::vector<Part> parts;
        for (int k = 0; parts.size() < 120; ++k)
        {
            parts.push_back ({ Part::sung, 0.5, 220.0 * std::pow (2.0, (k % 5) / 12.0), vowelSet[(size_t) k % 4] });
            parts.push_back ({ k % 3 == 0 ? Part::s : Part::gap, 0.12 });
        }
        double worst48 = 0.0, worst96 = 0.0;
        for (const double sr : { 48000.0, 96000.0 })
        {
            const double pace = xiao::timing::slowness();
            const double limit = sr > 50000.0 ? 1.2 : 1.0;
            auto& worst = sr > 50000.0 ? worst96 : worst48;
            const size_t block = sr > 50000.0 ? 1024 : 512;
            auto p = phrase (parts, sr);
            p.audio.resize ((size_t) (length * sr));
            TableVocal vocal (p.audio, sr);
            pitch (vocal, parts, sr);
            const auto in = wide (length, sr, -12.0);
            Carve c;
            c.prepare (sr);
            std::vector<float> l, r;
            const auto best = [&] (const CarveParams& params)
            {
                double b = 1.0e9;
                float sink = 0.0f;
                for (int k = 0; k < 3; ++k)
                {
                    l = in.l;
                    r = in.r;
                    c.setParams (params);
                    c.reset();
                    b = std::min (b, timeOf ([&]
                    {
                        for (size_t at = 0; at < l.size(); at += block)
                            c.process (l.data() + at, r.data() + at, (int) std::min<size_t> (block, l.size() - at), (std::int64_t) at, vocal);
                    }));
                    sink += l[1000];
                }
                (void) sink;
                return 100.0 * b / length;
            };
            std::string line;
            for (const auto mode : { Mode::linear, Mode::zeroLatency })
                for (const bool mid : { true, false })
                {
                    CarveParams params;
                    params.mode = mode;
                    params.midOnly = mid;
                    params.notes = true;
                    const double cost = xiao::timing::confirmed ([&] { return best (params); }, limit);
                    worst = std::max (worst, cost);
                    line += std::string (mode == Mode::linear ? "LINEAR" : "ZERO LATENCY") + (mid ? " " : " both sides ") + str (cost, 3)
                            + " % (" + str (cost / pace, 3) + "); ";
                }
            note ("NOTES on, 20 s, stereo, " + str (sr / 1000.0, 0) + " kHz, best of three, % of one core (at the quiet pace, the "
                  "machine " + str (pace, 2) + " times slower now): " + line);
        }
        expect (worst48 < 1.0, "the carve with NOTES is over the 1 % budget at 48 kHz: " + str (worst48, 3) + " %");
        expect (worst96 < 1.2, "the carve with NOTES is too slow at 96 kHz: " + str (worst96, 3) + " %");
    } });

    t.push_back ({ "cpu.analyser", [] {
        // The band analyser at 48 and 96 kHz: with voicing it is XIAO's tap (budget 0.3 % of a core, stage E), without it
        // it reads a companion's track. The best of three, raised and paced as cpu.carve
        const xiao::timing::Raised raised;
        const double length = 20.0;
        double worst = 0.0;
        for (const double sr : { 48000.0, 96000.0 })
        {
        const double pace = xiao::timing::slowness();
        std::vector<float> x;
        for (int k = 0; x.size() < (size_t) (length * sr); ++k)
        {
            const auto v = toFloat (vowel (220.0 * std::pow (2.0, (k % 5) / 12.0), 0.5, *vowelSet[(size_t) k % 4], sr, -18.0));
            x.insert (x.end(), v.begin(), v.end());
        }
        x.resize ((size_t) (length * sr));
        BandAnalyser a;
        a.prepare (sr);
        const auto hop = (size_t) a.hop();
        const auto best = [&] (bool voicing)
        {
            a.setVoicing (voicing);
            double b = 1.0e9;
            int sink = 0;
            for (int k = 0; k < 3; ++k)
                b = std::min (b, timeOf ([&]
                {
                    a.reset();
                    vocalmap::VocalFrame f;
                    for (size_t at = 0; at + hop <= x.size(); at += hop)
                    {
                        a.analyse (x.data() + at, f);
                        sink += f.voiced;
                    }
                }));
            (void) sink;
            return 100.0 * b / length;
        };
        const double withVoicing = xiao::timing::confirmed ([&] { return best (true); }, 0.3);
        const double without = xiao::timing::confirmed ([&] { return best (false); }, 0.3);
        worst = std::max (worst, withVoicing);
        note ("20 s at " + str (sr / 1000.0, 0) + " kHz, best of three: " + str (withVoicing, 3) + " % of one core (XIAO's tap; "
              + str (without, 3) + " % without voicing, as for a track); at the quiet pace " + str (withVoicing / pace, 3) + " and "
              + str (without / pace, 3) + " % (the machine " + str (pace, 2) + " times slower now)");
        }
        expect (worst < 0.3, "the analyser is too slow for XIAO's tap");
    } });

    return t;
}
}

int main (int argc, char** argv)
{
    const auto all = tests();
    std::vector<std::string> filters;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--list")
        {
            for (const auto& t : all)
                std::printf ("%s\n", t.name.c_str());
            return 0;
        }
        filters.push_back (a);
    }
    int count = 0, failed = 0;
    for (const auto& t : all)
    {
        bool chosen = filters.empty();
        for (const auto& f : filters)
            chosen = chosen || t.name.find (f) != std::string::npos;
        if (! chosen)
            continue;
        ++count;
        try
        {
            t.run();
            std::printf ("PASS %s\n", t.name.c_str());
        }
        catch (const Failure& f)
        {
            ++failed;
            std::printf ("FAIL %s: %s\n", t.name.c_str(), f.what.c_str());
        }
        std::fflush (stdout);
    }
    std::printf ("%d of %d passed\n", count - failed, count);
    return count == 0 || failed > 0 ? 1 : 0;
}
