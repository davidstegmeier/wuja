#pragma once

#include "companion/dsp/BandAnalyser.h"
#include "link/VocalFrame.h"

#include <array>

// XIAO CUT's decision (the companion, stage E: docs/COMPANION.md, "The carve"): hop by hop, how many dB to take off the
// track in each of the 48 bands, from the track's own bands and the vocal's frame, both read by the BandAnalyser.
//
//  1. What it listens to: the track's bands through LISTEN EQ's high and low cut (48 dB per octave each: a track 30 dB
//     over the vocal an octave past the cut no longer covers it, even by the -12 dB threshold below).
//  2. The masking model (MASK's, docs/EXTRAS.md, adapted to these bands): a loud band also covers its neighbours, the
//     ones above more. Each band spreads 7 dB down per band upwards (six bands) and 14 dB per band downwards (three):
//     MASK's 15 and 30 dB per third of an octave, a third of an octave being about 2.1 of these bands at 1 kHz.
//  3. The vocal's envelope: the loudest of each band and its two neighbours, so the gaps between a low voice's harmonics
//     (bands narrower than its harmonics' spacing) read as the voice there, and the cut does not follow the pitch.
//  4. Cover: the spread track over the vocal's envelope, dB. Above -12 dB the track starts to cover the vocal's band;
//     the excess is how far above. (MASK's own threshold is -6 dB, a noise masking a tone up to about 5 dB under it; but
//     each XIAO CUT hears only its own track, while the vocal is covered by all of them: tuned on real stems, -12 dB
//     opens the vocal most for what the tracks lose. docs/COMPANION.md, "Tuned on real material".)
//  5. How deep: ROOM's ceiling x tanh (share x ROOM x excess / ceiling): 1.5 times the excess at ROOM 50 % while it is
//     small, never past the ceiling, RANGE x ROOM^1.585 (4 dB at 50 %, 12 dB at 100 % with RANGE's 12 dB). Where the
//     excess passes the ceiling by more than 6 dB, the cut fades out over the next 6 dB (the payoff): a band the track
//     buries that deep stays covered whatever is cut, and cutting it costs the track the most.
//     Only where the vocal is (a band above -70 dBFS within 40 dB of its loudest, each softened over 6 dB), only while it
//     is voiced (the frame's voiced from 25 % to 75 %), and only within FOCUS (soft edges, a third of an octave).
//  6. Smooth in frequency: a binomial over five bands ([1 4 6 4 1] / 16, about a third of an octave at half height).
//  7. Smooth in time: each band rises over the attack and falls over the release, from SPEED, while the vocal sings.
//     Once it has not sung for 40 ms (a gap, a breath, an s), the cut lets go over 30 ms: nothing is taken in the gaps,
//     and a consonant's short gap inside a word is held. A cut under 0.01 dB with nothing wanted is 0: the track is
//     left alone to the bit.
// With no vocal frame, nothing is wanted and the cuts glide back. No make-up gain anywhere. No allocation, no JUCE.
namespace xiao::companion
{
enum class Focus
{
    all,
    body,       // 150 .. 600 Hz
    presence,   // 1 .. 5 kHz, the words
    air         // 6 .. 16 kHz
};

struct CurveSettings
{
    float room = 0.5f;             // ROOM 0..1
    float rangeDb = 12.0f;         // RANGE 1..24 dB: the deepest cut, at ROOM 100 %
    float speed = 0.5f;            // SPEED 0..1: attack 25 -> 5 ms, release 400 -> 60 ms (11 and 155 at 0.5)
    Focus focus = Focus::all;
    float listenLowHz = 20.0f;     // LISTEN EQ: the high-pass on the track it listens to (20 Hz and under: off)
    float listenHighHz = 20000.0f; // and the low-pass (20 kHz and over: off)
};

// The curve's constants (docs/COMPANION.md, "Tuned on real material"). The defaults are the carve's; the plugin never
// changes them. Only the tools set others (xiao-cut-render's --set, to tune on real stems).
struct CurveTuning
{
    float coverFromDb = -12.0f;                        // the cover threshold: above it the track covers the vocal
    float spreadUpDb = 7.0f, spreadDownDb = 14.0f;     // the masking model's slopes, dB per band (up, down)
    float vocalFloorDb = -70.0f, vocalRangeDb = 40.0f, activeSoftDb = 6.0f;   // where the vocal is
    float voicedFrom = 0.25f, voicedFull = 0.75f;      // the frame's voiced: no cut .. the full cut
    float attackSlowMs = 25.0f, attackFastMs = 5.0f;   // SPEED 0 .. 100 %, geometric
    float releaseSlowMs = 400.0f, releaseFastMs = 60.0f;
    float share = 3.0f;                                // the excess taken off: share x ROOM of it (under the ceiling)
    float payoffDb = 4.0f, payoffSoftDb = 6.0f;        // > 0: where the excess passes the ceiling by this much, less cut ...
    float payoffFloor = 0.4f;                          // ... down to this share of it (over payoffSoftDb)
    float gapHoldMs = 40.0f, gapReleaseMs = 30.0f;     // > 0: once the vocal has not sung for gapHoldMs, the cut falls
                                                       // over gapReleaseMs (or the release, if faster)
    // Tried on the real stems and left off (docs/COMPANION.md, "Tuned on real material"): each costs the tracks more
    // loudness for the room it makes
    float traceBack = 0.0f;                            // 0 .. 1: the cut moved to the bands the cover comes from
    int dilate = 0;                                    // each band's target the most within this many bands
    int smoothHalf = 2;                                // the binomial's half width, bands
};

class CutCurve
{
public:
    static constexpr CurveTuning tuned {};
    static constexpr int bands = BandAnalyser::numBands;
    static constexpr float coverFromDb = tuned.coverFromDb;
    static constexpr float spreadUpDb = tuned.spreadUpDb, spreadDownDb = tuned.spreadDownDb;
    static constexpr int spreadUpBands = 6, spreadDownBands = 3;
    static constexpr float vocalFloorDb = tuned.vocalFloorDb, vocalRangeDb = tuned.vocalRangeDb, activeSoftDb = tuned.activeSoftDb;
    static constexpr float voicedFrom = tuned.voicedFrom, voicedFull = tuned.voicedFull;
    static constexpr float roomExponent = 1.585f;   // log2 (3): 50 % is a third of the range
    static constexpr float idleDb = 0.01f;
    static constexpr float attackSlowMs = tuned.attackSlowMs, attackFastMs = tuned.attackFastMs;
    static constexpr float releaseSlowMs = tuned.releaseSlowMs, releaseFastMs = tuned.releaseFastMs;

    void prepare (double sampleRate, int hop);
    void reset() noexcept;
    void set (const CurveSettings&) noexcept;
    void setTuning (const CurveTuning&) noexcept;   // the tools only (allocates nothing; before playing)
    const CurveTuning& tuning() const noexcept { return tune; }

    // One hop: the track's band powers (mean squares, the analyser's scale) and the vocal's frame, or null for none
    void update (const std::array<double, bands>& trackPower, const vocalmap::VocalFrame* vocal) noexcept;

    float cutDb (int band) const noexcept { return cut[(size_t) band]; }        // 0 or above: taken off now
    float wantDb (int band) const noexcept { return want[(size_t) band]; }      // where it is heading
    float coverDb (int band) const noexcept { return cover[(size_t) band]; }    // spread track over the vocal (dB)
    float trackDb (int band) const noexcept { return track[(size_t) band]; }    // the track as it listens (dBFS)
    float vocalDb (int band) const noexcept { return vocal[(size_t) band]; }    // the vocal's envelope (dBFS)
    float deepestDb() const noexcept;
    bool cutting() const noexcept { return anyCut; }
    float ceilingDb() const noexcept { return ceiling; }

    static float focusWeight (Focus f, double hz) noexcept;

private:
    double sr = 48000.0;
    int hopSize = 256;
    float ceiling = 4.0f, amount = 0.5f, attack = 1.0f, release = 1.0f, gapRelease = 1.0f;
    int holdHops = 0, quietHops = 0;
    std::array<float, bands> listen {}, focusOf {};
    std::array<float, spreadUpBands + spreadDownBands + 1> kernel {};   // [j - b + spreadDownBands]: j's share at b
    std::array<float, bands> cut {}, want {}, cover {}, track {}, vocal {};
    bool anyCut = false;
    CurveSettings settings;
    CurveTuning tune;
};
}
