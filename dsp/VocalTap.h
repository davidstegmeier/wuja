#pragma once

#include "companion/dsp/BandAnalyser.h"
#include "link/VocalFrame.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

// XIAO's tap for the vocal map (stage E, docs/VOCAL_MAP.md): the engine hands it the vocal after the inserts and before
// the returns (so reverb and delay tails never ask the companions for room), sample by sample; it gathers hops of the
// mid ((L + R) / 2), fills a VocalFrame per hop (TapAnalyser: level, bands, voiced; TUNE's pitch from the engine) and
// hands it to its sink, the processor's vocal map. It only reads: the vocal goes on untouched.
//
// - Where a hop is in the song: the song position of the vocal at the tap, which is the position of the input sample it
//   came from, the chain's latency before the tap (GATE's lookahead, TUNE, SATURATE ...) earlier. The tap keeps the song's
//   changes (a start, a jump, a stop) in a queue by input sample and takes each one on as it reaches the tap, so after a
//   jump the vocal still in the chain (from before it) keeps its own positions and pass. Frames lie on the hop's grid
//   (songSample a multiple of the hop); a hop not heard whole in order (the first and last of a pass) is left out, so its
//   slot keeps what the last pass wrote there.
// - Passes: a new pass at every start of playback and every jump (a block that does not start within `tolerance`
//   samples of where the last one ended), counted on after startPassesAfter (the map's newest pass).
// - The transport stopped, or no position from the host: live frames (songSample -1), for the map's live ring.
//
// Threads: prepare() and startPassesAfter() before playing (not the audio thread: prepare allocates); block(), push() and
// finish() on the audio thread, no lock, no allocation. No JUCE, no shared memory: the sink is the processor's.
namespace xiao
{
// The analyser that fills each frame's levelDb, bandsDb and voiced: XIAO CUT's band analyser (stage E, E2's,
// docs/COMPANION.md "The band analyser"), the one the companion reads its own track and its sidechain with, so the vocal
// and the track are read on the same scale. Swapped in for E1's stand-in (link/StandInAnalyser.h) by E3; it runs once a
// hop on XIAO's audio thread (no allocation, lock or wait once prepared; about 0.1 % of a core at 48 kHz).
using TapAnalyser = companion::BandAnalyser;

// Where the tap's frames go: called on the audio thread, once a hop
struct VocalSink
{
    virtual void vocalFrame (const vocalmap::VocalFrame&) noexcept = 0;

protected:
    ~VocalSink() = default;
};

class VocalTap
{
public:
    static constexpr int maxPending = 64;                // song changes in flight through the chain's latency
    static constexpr std::int64_t tolerance = 2;         // samples a block may start off where the last one ended

    void prepare (double sampleRate);                    // allocates; the passes start again from 0
    void setSink (VocalSink* s) noexcept { sink = s; }   // null: nothing gathered, nothing analysed
    void startPassesAfter (std::uint32_t last) noexcept { passes = std::max (passes, last); }

    // Audio thread, once a process call before its samples: the song position of its first input sample (when the host
    // gives one), whether it plays, how many samples follow, and the chain's latency before the tap
    void block (bool positioned, std::int64_t songSample, bool playing, int numSamples, int latency) noexcept;

    // Audio thread, each sample of the vocal at the tap: true when a hop is full; finish() it then, with TUNE's pitch
    bool push (float left, float right) noexcept
    {
        const std::int64_t input = taps++ - latencyNow;   // the input sample this one came from
        while (pendingCount > 0 && pending[(size_t) pendingHead].at <= input)
            adopt();
        if (sink == nullptr)
            return false;
        if (tapSong)
        {
            const std::int64_t song = input + tapBase;
            if (filled > 0 && song != hopSong + filled)
                filled = 0;   // not the next sample of the hop (the latency moved): the hop is left out
            if (filled == 0)
            {
                if ((song & (std::int64_t) (hopSize - 1)) != 0)
                    return false;   // waiting for the next hop to start
                hopSong = song;
            }
        }
        else if (filled == 0)
            hopSong = -1;
        const float mid = 0.5f * (left + right);
        hop[(size_t) filled] = std::isfinite (mid) ? mid : 0.0f;
        return ++filled == hopSize;
    }
    void finish (float pitchHz) noexcept;

    std::uint32_t pass() const noexcept { return tapPass; }   // the pass at the tap (0: none yet)
    bool playing() const noexcept { return tapSong; }         // the tap is in a pass (false: live frames)
    int hopSamples() const noexcept { return hopSize; }

private:
    struct Change
    {
        std::int64_t at = 0;          // the input sample it holds from
        std::int64_t base = 0;        // song = input + base
        bool song = false;            // a pass (else: live)
        std::uint32_t pass = 0;
    };
    void adopt() noexcept;
    void queue (const Change&) noexcept;

    TapAnalyser analyser;
    VocalSink* sink = nullptr;
    int hopSize = 256;
    std::vector<float> hop;
    int filled = 0;
    std::int64_t hopSong = -1;

    // The input's side (block): input samples so far, where the song was expected to go on, and the passes started
    std::int64_t inputs = 0, expected = 0;
    bool inputSong = false;
    std::uint32_t passes = 0;
    std::array<Change, maxPending> pending {};
    int pendingHead = 0, pendingCount = 0;

    // The tap's side (push): tap samples so far, the latency this call, and the song as the tap has it now
    std::int64_t taps = 0;
    int latencyNow = 0;
    bool tapSong = false;
    std::int64_t tapBase = 0;
    std::uint32_t tapPass = 0;
};
} // namespace xiao
