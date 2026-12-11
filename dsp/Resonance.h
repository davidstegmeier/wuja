#pragma once

#include "ResonancePlace.h"   // the headers it reads, where this plugin keeps them

#include <array>
#include <complex>
#include <vector>

// RESONANCE (EVICT-PLAN.md, stage RES; docs/STAGE_RES.md): inside the EQ, before its bands. It turns down the narrow
// resonances that stick out of the track's own spectrum moment by moment, soothe's way, and leaves the track's notes and
// harmonics alone.
//
// Ported from SHIV's RESONANCE (Vocal chain, src/dsp/extras/Resonance.*, docs/RESONANCE.md), not copied: SHIV's tells a
// resonance from a voice's formant by the vowel changing, which an instrument never does. What is SHIV's, function by
// function, so a fix there can be carried here by hand: the FFT (transform), the morphology (morph), the harmonic spacing
// (readSpacing), the peak envelope (peakEnvelope), the tonality (readMoves, updateTonality), a peak read as a bell
// (findPeaks, asBell, skirtDb), the gaps between words, the bells (control: ATTACK in, RELEASE out, the centre gliding in
// octaves, recalculated every 8 samples and ramped sample by sample, off the path below 0.01 dB). What is EVICT's:
//  - Two ears. The high ear is SHIV's (21 ms, every quarter of it) and finds peaks from splitHz up. The low ear is the same
//    ear on the track brought down to 11 to 12 kHz (a lowpass of four Butterworth sections, every 4th, 8th or 16th sample
//    kept: never heard): 1024 points there are 85 to 93 ms long with bins of 11 to 12 Hz, so a bass's harmonics are
//    resolved. It finds peaks from LOW to splitHz, and runs only while LOW is under splitHz.
//  - The envelope joins any partials: the maxima are the loudest within 0.6 x the closer of the harmonic spacing and the
//    sound's lowest strong partial (a chord's partials are never further apart than its lowest note), so a chord reads as
//    the envelope its partials sample (SHIV's reads one voice's harmonic spacing, which on a chord is often far too wide).
//  - The evidence for instruments, in place of SHIV's vowel rule (the cut is DEPTH x the peak read as a bell x the
//    evidence, as SHIV's):
//     1. Held notes, soothe's way: a peak that stands out clearly and stays put gains a third of full evidence every
//        heldMs. A peak resting on one partial must stand out onePartialDb further (a chord's coinciding partials make
//        +6 dB at most). The sound's lowest strong partial and its octave are never cut (a lone fundamental stands out of
//        any envelope).
//     2. Changes of notes: the partials having moved (under half their power, further than a third of an octave from the
//        bell, within a bin of where the bell's snapshot had them), the bell asks where its peak went: stayed while the
//        partials beneath it moved is a third more (a resonance stays while the notes under it change); stayed with the
//        partials beneath it (a common tone, a pedal note) is nothing either way; moved with the partials is a partial of
//        the notes: no evidence, starting again from nothing at its new place. Positions, not levels: a duck, a fade or a
//        filter's level is not a change of notes. A peak gliding on its own while the partials hold is a third more (a
//        resonant filter's sweep), as SHIV's glide rule.
//  - A cut never comes in or lets go faster than one period of its centre, so a low cut never moves inside its own wave.
// Up to eight bells, shared by the two ears (each at most maxPerEar).
//
// The audio only goes through the bells (state-variable, minimum phase): latency() is 0. With nothing to cut, the output is
// the input to the bit. MIX blends; DELTA is the EQ's (Eq.h: only what RESONANCE takes away, the bands passed by), its fade
// here (deltaNow()). Off, the input comes out untouched; on and off fade over 20 ms. The same output whatever the block
// size. No allocation, lock or wait once prepared; input that is not finite is taken as silence. No JUCE.
namespace evict
{
namespace resonance
{
    inline constexpr int maxCuts = 8, maxPerEar = 6, maxPeaks = 16;
    inline constexpr float maxCutDb = 18.0f;
    inline constexpr float splitHz = 2000.0f;      // the low ear's peaks below, the high ear's above
    inline constexpr int perOctave = 48;           // the log-frequency axis the peaks are found on
    inline constexpr float kneeDb = 4.0f;          // SELECTIVITY's knee
    inline constexpr float smearBins = 0.5f;       // how much wider the analysis reads a peak than it is
    inline constexpr float bridgeShare = 2.5f;     // the envelope joins maxima no further apart than this x the fill
    inline constexpr float maxReadDb = 30.0f, widthDropDb = 6.0f;
    inline constexpr float fillShare = 0.6f;       // the maxima: the loudest within this x the partials' spacing
    inline constexpr float hullDropDb = 3.0f;      // EVICT's: a maximum this far under its neighbours' line is passed over
    inline constexpr float voicedCorrelation = 0.35f;
    // EVICT's: a peak on one partial must stand out this much further; the lowest strong partial (within lowestDb of the
    // loudest) and its octave are guarded within guardOctaves
    inline constexpr float lowestDb = 30.0f, guardOctaves = 1.0f / 12.0f;
    // EVICT's: the held rule (heldMs of a peak standing still for each third) and the changes of notes (the partials'
    // power within a bin of the snapshot's under notesMoved, outside notesAround octaves of the bell; beneath it, within
    // beneathOctaves or its own width, at least notesMoved for "stayed")
    inline constexpr float heldMs = 300.0f, evidenceStep = 0.34f, eventMs = 400.0f;
    inline constexpr float notesMoved = 0.5f, notesAround = 1.0f / 3.0f, beneathOctaves = 1.0f / 12.0f;
    inline constexpr float partialDb = 50.0f;      // partials this far under the loudest are not counted
    // SHIV's, kept: near is stayOctaves or spacingStay x the partials' spacing, plus the bell's own glide (velocityMs, at
    // most driftPerSecond, at most maxDriftOctaves); a glide of glideOctaves at minGlidePerSecond while the partials hold
    inline constexpr float stayOctaves = 1.0f / 24.0f, spacingStay = 0.5f, driftPerSecond = 0.4f, maxDriftOctaves = 1.0f / 3.0f;
    // EVICT's: near is at most this (a Q 8 resonance's half-gain points either side): a partial of the next note lands
    // within half the partials' spacing of any place by chance, and on a lead that is a fifth of an octave
    inline constexpr float notesNear = 0.09f;
    inline constexpr float velocityMs = 300.0f, glideOctaves = 0.125f, minGlidePerSecond = 0.1f, glideHold = 0.8f;
    inline constexpr float forgetMs = 3000.0f, onsetMs = 40.0f, quickReleaseMs = 10.0f;   // (SHIV's forget: 1 s)
    inline constexpr float sameShare = 0.008f;     // a partial within this share of a snapshot's (14 cents) is the same
    // EVICT's memory of resonances, per frequency (a 48th of an octave), each ear its own. A context is the time between
    // two changes of notes (the partials' power under notesMoved where the context's snapshot, taken settleMs in, had
    // them; at least contextMs long). When one ends, every frequency that stood out (for standShare of it or more, within
    // notesNear of a peak standing out clearly) with another partial beneath it than in the last context it stood out
    // gains recurrenceStep of the way to 1; with the same partial (a common tone) it stays as it was; one that did not
    // stand out loses recurrenceStep of what it had. The evidence it gives: none up to recurrenceFrom, all from
    // recurrenceFull
    inline constexpr float settleMs = 60.0f, contextMs = 250.0f, standShare = 0.3f, recurrenceStep = 1.0f / 3.0f;
    inline constexpr float recurrenceFrom = 0.35f, recurrenceFull = 0.75f;
    inline constexpr float persistFallMs = 2000.0f, typicalMs = 300.0f, relaxDb = 3.0f, faintHoldMs = 400.0f;
    inline constexpr float maxLift = 2.0f, broadShare = 0.35f, minExcessDb = 1.0f;
    inline constexpr float jitterMs = 30.0f, steadyJitter = 2.0f, noisyJitter = 4.5f, swingDb = 2.0f;
    inline constexpr float gapDb = 30.0f, gapFallDbPerSecond = 10.0f, gateDb = 70.0f, floorDb = -100.0f;
    inline constexpr float inputLimit = 1000.0f;

    inline constexpr float onePartialDb = 3.0f;    // a peak on one partial stands out this much further to count at all

    // PROOF (0..1) sets how much the evidence asks, between soothe's way (0: whatever stands out and holds, an
    // instrument's own standing partials too) and only what has proved itself over changes of notes (1). Measured on
    // CARVE's stems, Wuji's sounds and the tests' own (docs/STAGE_RES.md, "PROOF")
    struct Margins
    {
        float heldBumpDb = 0.0f;                   // the held rule: a bump this much over SELECTIVITY's threshold
        float heldOneDb = 3.0f, heldOneCap = 1.0f; // the held rule: one partial this much over it, and at most this sure
        float memoryRelaxDb = 3.0f;                // the memory counts a peak standing out this much less than a cut needs
    };
    inline Margins marginsFor (float proof) noexcept
    {
        return { 6.0f * proof, 3.0f + 3.0f * proof, 1.0f - proof, 3.0f - 2.0f * proof };
    }
}

// One ear: an FFT beside the signal, its peak envelope, what stands out of it and the peaks read as bells (SHIV's
// analysis, two of them in EVICT)
struct ResonanceEar
{
    struct Config
    {
        double seconds = 0.0213;                   // the window (fftSizeFor), or points when fixedSize > 0
        int fixedSize = 0;
        float averageMs = 15.0f;
        float gridLowHz = 150.0f, gridHighHz = 20000.0f;
        float defaultFillHz = 100.0f, maxFillHz = 960.0f, bridgeMinHz = 600.0f;
        float lowestSpacingHz = 140.0f, highestSpacingHz = 1600.0f, spacingFromHz = 500.0f, spacingToHz = 6000.0f;
        float rippleHalfHz = 750.0f, jitterHalfHz = 400.0f, lowestPartialFromHz = 100.0f;
    };
    struct Peak
    {
        float octave = 0.0f, logQ = 0.0f;          // read as a bell: centre and Q (log2) ...
        float gainDb = 0.0f;                       // ... and its gain
        float excessDb = 0.0f;                     // how far it stood out
        float sparse = 0.0f;                       // 1 when it rests on one partial, 0 from two spacings wide
        float tonal = 1.0f;                        // 1 steady, 0 jumping about as noise does
        bool guarded = false;                      // the sound's lowest strong partial or its octave
    };

    void prepare (const Config&, double rate);
    void clear() noexcept;
    // One sample in (both sides); true when an analysis is due (then begin(), or analyse())
    bool push (float l, float r) noexcept;
    // An analysis in pieces, so that no callback of a few samples carries a whole one (at 192 kHz the high ear's FFT alone
    // is longer than a block of 16): begin() takes the window off the ring (at once, before the ring moves on), step()
    // does the next piece, true when the analysis is done (its peaks read). The same bits as analyse(), only later
    void begin() noexcept;
    bool step (float lowOctave, float highOctave, float depth, float thresholdDb, int openHalf, float qMin, float qMax) noexcept;
    bool busy() const noexcept { return stage != 0; }
    void analyse (float lowOctave, float highOctave, float depth, float thresholdDb, int openHalf, float qMin, float qMax) noexcept;

    // How far the partials stayed where a snapshot had them: the share of this analysis' partials' power at one of the
    // snapshot's (its frequency within sameShare of it, or a third of a bin), outside (beneath false) or within (beneath
    // true) `around` octaves of `octave`. -1: none there. A snapshot holds, per bin, the frequency of the partial there (0:
    // none)
    float partialsStayed (const float* snapshot, float octave, float around, bool beneath) const noexcept;
    void snapshot (float* out) const noexcept;
    // EVICT's: the evidence the memory of resonances gives at a frequency (log2 Hz), 0..1
    float evidenceAt (float octave) const noexcept;
    int bins() const noexcept { return n / 2 + 1; }
    float gridAt (const std::vector<float>& values, float hz) const noexcept;

    Config cfg;
    double sr = 48000.0;
    int n = 1024, hop = 256, writeAt = 0, hopCountdown = 0;
    double binHz = 46.875, levelScale = 1.0;
    std::vector<float> ringL, ringR;
    std::vector<int> reversed;
    std::vector<double> twiddleRe, twiddleIm;
    std::vector<std::complex<double>> spectrum;
    std::vector<double> window, average;
    double averageCoef = 1.0;
    int kFrom = 1, kTo = 2, fillBins = 1, defaultFillBins = 1, maxFillBins = 1, bridgeMinBins = 12;
    std::vector<float> level, dilated, upper;
    int sFrom = 1, sTo = 2, lagFrom = 3, lagTo = 4, rippleHalf = 16;
    std::vector<double> runningSum, ripple, correlation;
    float spacingHz = 0.0f, lowestPartialHz = 0.0f, partialSpacingHz = 0.0f;
    int points = 0;
    std::vector<int> pointFrom, pointTo, pointTop;
    std::vector<float> pointBin, envelope, eroded, base, excess, jitterGrid, jitter;
    std::vector<double> instant, previous;
    std::vector<float> forward, backward;
    std::vector<int> maximaAt;
    std::vector<float> maximaMoved, maximaOwn, maximaPower;
    int jitterHalf = 8;
    std::vector<int> candidates;
    std::vector<unsigned char> taken;
    // EVICT's: this analysis' partials (each a bin loudest within two either way, within partialDb of the loudest)
    std::vector<int> partialAt, hull;
    std::vector<float> partialPower, partialHz, vertexExcess;
    int partialCount = 0, hullCount = 0, bridgeBins = 1;
    std::array<Peak, resonance::maxPeaks> peaks {};
    int peakCount = 0;
    // EVICT's memory of resonances (per point of the log axis) and the context it is filled from
    std::vector<float> contextSnapshot, contextSum, contextPartial, lastPartial, recurrence, standNow, partialNow;
    std::vector<unsigned char> lastStood;
    int contextCount = 0, settleHops = 3, contextHops = 12;
    bool contextSnapped = false;
    long long contexts = 0;                        // changes of notes so far
    float recentLoudest = -200.0f, gapFallDb = 0.0f;
    bool inGap = true;
    long long hopCount = 0, wordStart = -1000000;
    float hopSeconds = 0.005f;

private:
    static constexpr int passesPerStep = 4;        // the FFT's passes in one step
    int stage = 0, nextLen = 4;                    // 0 idle, 1 the FFT's first pass due, 2 its passes from nextLen, 3, 4
    void transform() noexcept;
    void transformBegin() noexcept;
    void transformPass (int len) noexcept;
    void readLevels() noexcept;
    bool readShape (float lowOctave, float highOctave, float depth, float thresholdDb, int openHalf, float qMin, float qMax) noexcept;
    float stepNow = -240.0f;
    void readSpacing() noexcept;
    void readPartials (float loudestDb) noexcept;
    int readMoves() noexcept;
    void updateTonality (int maxima) noexcept;
    void peakEnvelope() noexcept;
    void findPeaks (float loudest, float lowOctave, float highOctave, float depth, float thresholdDb, int openHalf, float qMin, float qMax) noexcept;
    void updateContexts (float thresholdDb) noexcept;

public:
    // The changes of notes: found by this ear (ownContexts), or handed to it by the other (closeContext: the low ear's
    // resolved partials find them; the high ear's, unresolved on a dense pad, jitter between analyses)
    bool ownContexts = true;
    float memoryRelaxDb = 3.0f;                    // PROOF's (resonance::Margins)
    bool closedContext = false;                    // set by updateContexts() when it closed one, for the other ear
    void closeContext() noexcept;
};

class Resonance
{
public:
    void prepare (double sampleRate);   // allocates (about 200 KB at 48 kHz)
    void reset() noexcept;
    int latency() const noexcept { return 0; }

    void setUp (const ResonanceParams&) noexcept;   // once a block (or at any sample)
    bool running() const noexcept { return ! fade.stopped(); }
    // One sample of both sides, in place: what RESONANCE leaves (MIX applied, DELTA not: that is the EQ's)
    void process (float& left, float& right) noexcept;
    float deltaNow() const noexcept { return deltaFade.now; }   // DELTA's fade, 0..1, after the last process()
    float fadeNow() const noexcept { return fade.now; }

    // For the window (and the tests). A cut as it is applied now: its centre, Q and gain (0 or below; 0 when unused)
    struct Cut
    {
        float hz = 1000.0f, q = 4.0f, db = 0.0f;
    };
    Cut cut (int i) const noexcept;
    float responseDb (float hz) const noexcept;    // all cuts together at hz, as they are now
    float deepestDb() const noexcept;              // the deepest cut now (0 or below)
    int cutting() const noexcept;                  // how many bells cut now
    // For the tests and the probe: how each bell stands
    enum class Rule : int { none = 0, held, notes, glide };
    struct BellState
    {
        bool tracking = false;
        int ear = 0;                               // 0 high, 1 low
        float hz = 0.0f, evidence = 0.0f, targetDb = 0.0f;
        Rule lastRule = Rule::none;
        bool guarded = false;
        float sparse = 0.0f, excessDb = 0.0f;      // its peak's, as last seen: 1 one partial; how far it stood out
    };
    BellState bellState (int i) const noexcept;
    const ResonanceEar& ear (int which) const noexcept { return which == 0 ? high : low; }
    bool lowEarRunning() const noexcept { return lowOn; }

private:
    static constexpr int controlEvery = 8;         // samples between the bells' recalculations, ramped between

    struct Slot
    {
        bool active = false, onPath = false;
        int ear = 0;
        float cutDb = 0.0f, targetDb = 0.0f;
        float octave = 10.0f, targetOctave = 10.0f, logQ = 2.0f, targetLogQ = 2.0f;
        float evidence = 0.0f, own = 0.0f;         // as cut (the larger of its own and the memory's); its own: held, glide
        float typicalDb = 0.0f, typicalExcessDb = 0.0f;
        float anchor = 10.0f;                      // where the peak was when the snapshot was taken ...
        long long snapshotAt = 0;                  // ... and when (the ear's analyses)
        long long stillSince = 0;                  // since when it has stood still (for the held rule)
        long long lastClearAt = -1, raisedAt = -1000000;
        bool jumped = false, quick = false, guarded = false;
        Rule lastRule = Rule::none;
        Rule ownFrom = Rule::none;                 // the rule that last raised its own: held evidence is checked again
        float sparse = 0.0f, excessDb = 0.0f;
        float velocity = 0.0f;
        int unclear = 0, unseen = 0;
        float madeDb = -1.0f, madeOctave = 0.0f, madeLogQ = 0.0f;
        xiao::filters::Coefficients c;
        float stepA1 = 0.0f, stepA2 = 0.0f, stepA3 = 0.0f, stepM1 = 0.0f;
        int ramp = 0;
        std::array<xiao::filters::State, 2> state;
    };
    struct EarTiming                               // per ear: its analyses' rate turned into counts and coefficients
    {
        float persistFall = 1.0f, typicalCoef = 1.0f, velocityCoef = 0.02f;
        int faintHops = 75, forgetHops = 190, onsetHops = 8, eventHops = 47, heldHops = 56;
    };

    void clearRun() noexcept;
    void assign (int which) noexcept;
    void control() noexcept;
    float* snapshotOf (int slot) noexcept { return snapshots.data() + (size_t) slot * (size_t) snapStride; }

    double sr = 48000.0;
    ResonanceEar high, low;
    EarTiming timing[2];
    // The low ear's feed: four Butterworth lowpass sections per side, every decimate-th sample kept
    std::array<xiao::filters::Coefficients, 4> lowpass {};
    std::array<std::array<xiao::filters::State, 2>, 4> lowpassState {};
    int decimate = 4, decimateCount = 0;
    bool lowOn = false, highOn = true;
    std::array<Slot, resonance::maxCuts> slots;
    std::vector<float> snapshots;                  // maxCuts x snapStride: each bell's partials when its snapshot was taken
    int snapStride = 0;
    int controlCountdown = 0;
    static constexpr int stepEvery = 16;           // samples between two pieces of an analysis (one piece of one ear)
    int stepCountdown = 0;
    void finish (int which) noexcept;              // an analysis done: its peaks to the bells
    float quickCoef = 1.0f, glideCoef = 1.0f, qGlideCoef = 1.0f;

    // Settings, as setUp made them
    float depth = 0.8f, thresholdDb = 4.5f, qMin = 3.0f, qMax = 20.0f;
    resonance::Margins margins {};
    int openHalf = 12;
    float lowOctave = 0.0f, highOctave = 0.0f, attackMs = 5.0f, releaseMs = 80.0f;
    float attackCoef = 1.0f, releaseCoef = 1.0f;

    xiao::dyn::Fade fade, deltaFade;
    xiao::dyn::Glide mixGlide;
};
}
