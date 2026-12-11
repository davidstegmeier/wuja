#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// One hop of XIAO's processed vocal, as XIAO CUT (the companion, stage E: docs/STAGE_E.md) reads it from the vocal map.
//
// Pinned before the night's work (7 November 2026) so its pieces can be built side by side:
//  - the vocal map (src/link/VocalMap.*): the shared memory XIAO writes these frames into, one per hop along the song,
//    and the companion reads them from;
//  - the carve (src/companion/dsp/): the analyser that fills bandsDb and voiced (one analyser, used by XIAO's tap, by the
//    companion for its own track and for its sidechain, so the vocal and the track are read on the same scale) and what
//    the companion does with them.
// The band layout (where each of the numBands bands lies) belongs to that analyser; this header only fixes how many
// there are and how a level is stored. A change to this layout needs a new map version (the map's name carries it).
//
// No JUCE, no allocation; the frame is trivially copyable, so it can live in shared memory as it is.
namespace xiao::vocalmap
{
inline constexpr int layoutVersion = 1;
inline constexpr int numBands = 48;

// One hop: 256 samples up to 48 kHz, 512 up to 96 kHz, 1024 above (about 5.3 ms at 48 kHz)
inline int hopFor (double sampleRate) noexcept
{
    return sampleRate <= 48000.5 ? 256 : (sampleRate <= 96000.5 ? 512 : 1024);
}

// A level in dBFS kept in one byte: 0.5 dB steps from -120 dB (0) to +7.5 dB (255)
inline constexpr float floorDb = -120.0f;
inline constexpr float stepDb = 0.5f;

inline std::uint8_t encodeDb (float db) noexcept
{
    if (! (db > floorDb))   // NaN and anything at or below the floor
        return 0;
    return (std::uint8_t) std::clamp ((int) std::lround ((db - floorDb) / stepDb), 0, 255);
}

inline float decodeDb (std::uint8_t code) noexcept { return floorDb + stepDb * (float) code; }

struct VocalFrame
{
    // Song position, in samples at the host's rate, of the hop's first sample, in the vocal's own time: the host's
    // position of XIAO's output less XIAO's latency, so it lines up with the song as the host compensates it. A multiple
    // of the hop; -1 = no position (transport stopped: the frame belongs to the live ring, not the song)
    std::int64_t songSample = -1;
    // The playback pass that wrote it: XIAO starts a new pass at every start of playback and every jump back. 0 = never
    // written
    std::uint32_t pass = 0;
    // The hop's level: the RMS of the mid ((L + R) / 2), dBFS
    float levelDb = floorDb;
    // Each band's level, encodeDb (layout: the carve's analyser)
    std::uint8_t bandsDb[numBands] {};
    // 0..255: how sure the analyser is that the hop is sung (a voiced sound), not an s, a breath or silence
    std::uint8_t voiced = 0;
    std::uint8_t reserved[3] {};
    // TUNE's detected pitch while TUNE is on and hears a note, else 0
    float pitchHz = 0.0f;
};

static_assert (sizeof (VocalFrame) == 72, "VocalFrame's layout is shared between processes: change layoutVersion with it");
} // namespace xiao::vocalmap
