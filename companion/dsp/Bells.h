#pragma once

#include "companion/dsp/BandAnalyser.h"
#include "companion/dsp/Notes.h"
#include "companion/dsp/Svf.h"

#include <array>

// XIAO CUT's ZERO LATENCY mode (the companion, stage E: docs/COMPANION.md, "The two modes"): up to eight smooth bells
// on the audio path (minimum phase, state-variable, RESONANCE's bell), steered hop by hop from the band curve. No latency.
//
// The fit, each hop: the deepest band of what is left of the curve gets a bell there, as deep as it, as wide as the curve
// is at half that depth (a bell is exactly half its depth, in dB, where |f/f0 - f0/f| = 1/Q, whatever its gain), Q held
// from 0.35 to 5; its exact response is taken off what is left, and so on while something over fitFloorDb is left. The
// bells' centres sit on the bands' centres.
// Each bell found takes the slot of the nearest bell within matchOctaves, or a free one, so a cut that moves glides
// instead of jumping: depth over gainGlideMs (deeper over riseGlideMs), centre and width over centreGlideMs. A slot that
// cuts reuseDb or more glides only within deepGlideOctaves (E6): farther, it lets go and the bell starts afresh where it is
// wanted, so a deep bell never sweeps across the others. A slot no bell wants lets go the same way and leaves the audio
// path below 0.01 dB. Coefficients are worked out every controlEvery samples (twice as many at
// 88.2 and 96 kHz: the same time) and ramped sample by sample in between (no zipper). With no bell on the path the output
// is the input to the bit. No allocation, no JUCE.
namespace xiao::companion
{
class BellCarve
{
public:
    static constexpr int maxBells = 8;
    static constexpr int channels = 3;             // the mid, the left, the right: whichever the carve runs
    static constexpr int controlEvery = 32;
    static constexpr float fitFloorDb = 0.2f, minQ = 0.35f, maxQ = 5.0f, matchOctaves = 0.5f;
    static constexpr float gainGlideMs = 5.0f, centreGlideMs = 20.0f, idleDb = 0.01f;
    // E6: a bell deepens over riseGlideMs (it lets go over gainGlideMs), and a slot cutting reuseDb or more glides only
    // within deepGlideOctaves; so where one bell hands a hill to another, the cut dips no deeper than the curve
    static constexpr float riseGlideMs = 6.0f, deepGlideOctaves = 0.2f;
    static constexpr float reuseDb = 0.5f;         // a slot in use is taken for a bell elsewhere only while it cuts less
    static constexpr float leakDb = 0.3f;          // the most a bell's skirt cuts in the nearest band the curve leaves alone ...
    static constexpr float idleFloorDb = 0.05f;    // ... a band the curve cuts less than this

    void prepare (double sampleRate);
    void reset() noexcept;
    void restartChannel (int channel) noexcept;    // its filters' states cleared (before it runs again)

    void steer (const std::array<float, BandAnalyser::numBands>& cutDb) noexcept;   // once a hop
    // NOTES (Notes.h): a bell of its own on each note, Notes::q() wide, gliding over Notes::glideMs, side by side after
    // the eight (each on what the eight leave, their changes added: their cascade to within 0.1 dB); all zero: none
    void steerNotes (const Notes&) noexcept;       // once a hop
    // One sample of each channel run[c] says to run, through the bells, in place
    void process (float* x, const bool* run) noexcept;

    bool active() const noexcept;                  // a bell on the audio path (NOTES' too)
    struct Bell
    {
        float hz = 1000.0f, q = 1.0f, db = 0.0f;   // db: 0 or below
    };
    Bell bell (int i) const noexcept;
    Bell target (int i) const noexcept;            // what the fit asked of slot i
    Bell note (int i) const noexcept;              // NOTES' bell i as it runs now (db 0: off the path)
    float responseDb (double hz) const noexcept;   // all bells as they run now (NOTES' too)

    // The cut (dB, 0 or above) a bell of depth cutDb and Q makes `octaves` from its centre: the analogue section's
    static float bellCutDb (float cutDb, float q, float octaves) noexcept;

private:
    struct Slot
    {
        bool used = false, onPath = false;
        float db = 0.0f, targetDb = 0.0f;          // the cut, 0 or above
        float octave = 10.0f, targetOctave = 10.0f;   // log2 (Hz)
        float logQ = 0.0f, targetLogQ = 0.0f;
        float madeDb = -1.0f, madeOctave = 0.0f, madeLogQ = 0.0f;
        svf::Coefficients c;
        float stepA1 = 0.0f, stepA2 = 0.0f, stepA3 = 0.0f, stepM1 = 0.0f;
        int ramp = 0;
        std::array<svf::State, channels> state {};
    };
    struct Wanted
    {
        int band = 0;
        float q = 1.0f, db = 0.0f;
    };

    void control() noexcept;
    void control (Slot&, float gainK, float centreK, float riseK) noexcept;
    void tick (Slot&, float* x, const bool* run) noexcept;

    double sr = 48000.0;
    int countdown = 0, every = controlEvery;            // samples per control tick at this rate
    float gainCoef = 1.0f, centreCoef = 1.0f, noteCoef = 1.0f, riseCoef = 1.0f;
    std::array<Slot, Notes::count> notes {};            // NOTES' bells, one a note
    std::array<float, BandAnalyser::numBands> octaveOf {};
    // u (b, j) = f_b / f_j - f_j / f_b: where a bell at band j is in its skirt at band b
    std::array<std::array<float, BandAnalyser::numBands>, BandAnalyser::numBands> skirt {};
    std::array<Slot, maxBells> slots {};
};
}
