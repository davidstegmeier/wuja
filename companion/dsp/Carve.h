#pragma once

#include "companion/dsp/BandAnalyser.h"
#include "companion/dsp/Bells.h"
#include "companion/dsp/Curve.h"
#include "companion/dsp/Linear.h"
#include "companion/dsp/Notes.h"
#include "link/VocalFrame.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

// XIAO CUT (the companion, stage E: docs/COMPANION.md): it turns a track down only where and while the vocal needs room.
//
// Hop by hop (vocalmap::hopFor (rate) samples) the track's own bands are read by the BandAnalyser (the mid; the mid and
// the side's powers summed with MID ONLY off), the vocal's frame for the same part of the song is asked of a VocalSource,
// and CutCurve turns the two into a cut per band (Curve.h). The audio then goes through one of two engines:
//  - LINEAR (the default): an STFT (Linear.h), linear phase, latency() samples late (2048 at 44.1 and 48 kHz). Each frame
//    is carved by the curve made for its centre, so the track's reading and the vocal's line up with the audio cut.
//  - ZERO LATENCY: up to eight bells drawn from the curve (Bells.h), minimum phase, latency 0.
// NOTES (off by default, Notes.h): narrow cuts on the vocal's pitch (the frame's pitchHz) and its first overtones, as deep
// again as the curve cuts there, in both modes; no pitch, no notes.
// Switching the mode, BYPASS, DELTA or MID ONLY crossfades over fadeMs. BYPASS in LINEAR keeps the latency (the input
// delayed), so the host's compensation holds.
//
// The vocal's frames, asked by song position (the host's position of the input, at its rate) at the end of each hop
// (X: the song position just after it), until one is there:
//  - LINEAR: first X - 3 hops, the frame lined up with the hop the curve is for (two hops back: the STFT's centre). It is
//    there once XIAO has played it: in this pass while XIAO is up to two hops behind, or in an earlier one;
//  - ZERO LATENCY: first X - hop + the analyser's lag (the vocal centred on now: XIAO two hops ahead, or an earlier
//    pass), then X - hop;
//  - then, in both, the hop that ends at X - B for B = LINEAR's latency (42.7 ms at 48 kHz), 100 ms and 200 ms: there
//    while XIAO is up to B behind in a first pass (later than lined up by about B, but a cut).
// Each is counted from the hop's own song position, so after a jump the audio still in the carve keeps its place. No
// frame from any: no cut (it glides back). ROOM 0 or no vocal: the input comes out to the bit (in LINEAR, latency()
// samples late, exactly).
//
// The same output whatever the block size. No allocation, lock or wait once prepared; input that is not finite is taken
// as silence. No JUCE.
namespace xiao::companion
{
// Where the carve gets the vocal's frames: E3 connects it to the vocal map's reader (src/link/) and the sidechain
class VocalSource
{
public:
    virtual ~VocalSource() = default;
    // The frame of the hop that holds songSample (song position at the host's rate, in the vocal's own time); false: none
    virtual bool frameAt (std::int64_t songSample, vocalmap::VocalFrame& out) const noexcept = 0;
};

class NoVocal final : public VocalSource
{
public:
    bool frameAt (std::int64_t, vocalmap::VocalFrame&) const noexcept override { return false; }
};

enum class Mode
{
    linear,
    zeroLatency
};

struct CarveParams
{
    float room = 0.5f;               // ROOM 0..1: 0 leaves the track alone; 50 % cuts up to about 4 dB, 100 % up to RANGE
    Focus focus = Focus::all;        // FOCUS
    bool midOnly = true;             // MID ONLY
    float rangeDb = 12.0f;           // RANGE 1..24 dB: the deepest cut (at ROOM 100 %)
    float speed = 0.5f;              // SPEED 0..1: attack and release (slow .. fast)
    Mode mode = Mode::linear;        // MODE
    bool delta = false;              // DELTA: only what is taken out
    float listenLowHz = 20.0f;       // LISTEN EQ: what it listens to, high-passed (20 Hz: off) ...
    float listenHighHz = 20000.0f;   // ... and low-passed (20 kHz: off)
    bool bypass = false;             // BYPASS
    bool notes = false;              // NOTES: narrow cuts on the vocal's pitch and its first overtones (Notes.h)
};

class Carve
{
public:
    static constexpr float fadeMs = 20.0f;
    static constexpr int history = 16;               // hops of the track's readings kept
    static constexpr std::array<float, 2> behindMs { 100.0f, 200.0f };   // the farthest lookups back, after LINEAR's latency

    void prepare (double sampleRate);                // allocates
    void reset() noexcept;
    void setParams (const CarveParams&) noexcept;    // once a block (or at any sample)
    void setTuning (const CurveTuning& t) noexcept { cut.setTuning (t); }   // the tools only (Curve.h); before playing

    int latency() const noexcept { return latencyFor (params.mode, sr); }   // of the mode set
    static int latencyFor (Mode mode, double sampleRate) noexcept;

    // left, right: numSamples each, in place (right null: mono). songSampleOfInput: the song position of left[0]
    void process (float* left, float* right, int numSamples, std::int64_t songSampleOfInput, const VocalSource& vocal) noexcept;

    // For the window and the tests
    const CutCurve& curve() const noexcept { return cut; }
    const BellCarve& bells() const noexcept { return zl; }
    const LinearCarve& linear() const noexcept { return lin; }
    const std::array<float, BandAnalyser::numBands>& bandGains() const noexcept { return gains; }
    int hop() const noexcept { return hopSize; }
    bool hasVocal() const noexcept { return following; }
    const vocalmap::VocalFrame& vocalFrame() const noexcept { return lastVocal; }   // the latest one found
    const Notes& notes() const noexcept { return noted; }                          // NOTES' cuts now (all 0: none)
    struct Counts
    {
        long long hops = 0, lined = 0, fallback = 0, missing = 0;   // hops; frames found where asked first, later, none
    };
    const Counts& counts() const noexcept { return tally; }

private:
    struct Ramp
    {
        float value = 0.0f, target = 0.0f, step = 1.0f;
        void prepare (double sampleRate, float ms) noexcept { step = (float) (1.0 / std::max (1.0, ms * 0.001 * sampleRate)); }
        void set (float t) noexcept { target = t; }
        void jump() noexcept { value = target; }
        float next() noexcept
        {
            if (value < target)
                value = std::min (target, value + step);
            else if (value > target)
                value = std::max (target, value - step);
            return value;
        }
    };

    void endOfHop (const VocalSource& vocal) noexcept;
    bool ask (const VocalSource& vocal, std::int64_t at) noexcept;
    void clearRun() noexcept;

    double sr = 48000.0;
    int hopSize = 256, lag = 512, lineDelay = 2, filled = 0;
    std::array<std::int64_t, 3> behindSamples {};     // LINEAR's latency, behindMs, as samples
    long long hops = 0;
    CarveParams params;
    BandAnalyser trackMid, trackSide;
    bool sideRunning = false;
    std::vector<float> hopMid, hopSide;
    std::array<std::array<double, BandAnalyser::numBands>, history> track {};
    std::array<std::int64_t, history> songAt {};
    CutCurve cut;
    std::array<float, BandAnalyser::numBands> gains {};
    LinearCarve lin;
    BellCarve zl;
    bool zlRunning = false, runMid = true, runSides = false;
    Ramp mode, delta, bypass, midOnly;
    vocalmap::VocalFrame lastVocal {}, asked {};
    Notes noted;
    bool following = false;
    Counts tally;
};
}
