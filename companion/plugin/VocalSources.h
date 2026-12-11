#pragma once

#include "companion/dsp/BandAnalyser.h"
#include "companion/dsp/Carve.h"
#include "link/VocalMapReader.h"

#include <array>
#include <cstdint>
#include <vector>

// Where XIAO CUT's carve gets the vocal from (stage E · E3, docs/COMPANION.md "The plugin"): the carve asks a
// companion::VocalSource for the frame of the hop holding a song position; the plugin answers from one of three places.
//
// - The sidechain (SidechainVocal): a vocal sent to XIAO CUT's sidechain input, read by the same band analyser as XIAO's
//   tap, in hops on the song's grid as XIAO's map has them (a frame's songSample a multiple of the hop; a hop not heard
//   whole in order is left out), kept in a ring by song position. Audio there wins over the link: a hop at activeDb or
//   louder makes the sidechain lead for holdSeconds (so a phrase's gaps do not hand it back to the link and back).
// - The vocal map (VocalMapReader::Session, E1's), read at the song position asked: the frame from the pass playing now
//   ("live") or from the last time that part played ("from the last pass").
// - With the transport stopped: the map's live ring, the newest frame by the clock, whatever position is asked (no head
//   start: best effort while just playing around), and none once it is older than liveMaxAgeUs.
//
// No JUCE, no allocation once prepared; the audio thread's (one thread).
namespace xiao::cut
{
class SidechainVocal
{
public:
    static constexpr int ringHops = 128;               // 683 ms at 48 kHz: the carve looks back 200 ms at most
    static constexpr float activeDb = -60.0f;          // a hop this loud (its mid's RMS, dBFS): the sidechain has audio
    static constexpr double holdSeconds = 2.0;         // ... and leads this long after the last such hop

    void prepare (double sampleRate);                  // allocates
    void reset() noexcept;

    // Audio thread, once a block before the carve: n samples of the sidechain (right null: mono) whose first sample is at
    // songSample. Without a sidechain this block: none() (the hold runs down)
    void push (const float* left, const float* right, int n, std::int64_t songSample) noexcept;
    void none (int n) noexcept;

    bool active() const noexcept { return holdLeft > 0; }   // it has had audio within holdSeconds
    bool frameAt (std::int64_t songSample, vocalmap::VocalFrame& out) const noexcept;
    float levelDb() const noexcept { return lastLevel; }    // the newest hop's
    int hop() const noexcept { return hopSize; }

private:
    companion::BandAnalyser analyser;
    int hopSize = 256, shift = 8;
    std::int64_t holdSamples = 96000, holdLeft = 0;
    std::vector<float> gathered;
    int filled = 0;
    std::int64_t hopSong = 0;
    std::array<vocalmap::VocalFrame, ringHops> ring {};
    float lastLevel = vocalmap::floorDb;
};

// What the frames found came from, for the status line and the timing log
enum class Source : int
{
    none,        // no frame found
    current,     // the map, this pass ("live")
    older,       // the map, an older pass ("from the last pass")
    ring,        // the map's live ring (the transport stopped: "live")
    sidechain    // the sidechain
};
inline constexpr int numSources = 5;

// The carve's VocalSource: the sidechain while it leads, else the map (or its live ring while stopped). Set up once a
// block (begin) with the block's Session; counts each frame it gives by where it came from.
class LinkVocal final : public companion::VocalSource
{
public:
    static constexpr std::int64_t liveMaxAgeUs = 250000;   // a live frame older than this: XIAO is not playing

    struct Hits
    {
        long long current = 0, older = 0, ring = 0, sidechain = 0;
        long long total() const noexcept { return current + older + ring + sidechain; }
    };

    // Audio thread, once a block. session: null (no maps); follow: 0 every XIAO combined, or one XIAO's id (xiaoId);
    // stopped: the transport is not playing (the live ring); side: the sidechain, which answers alone while it leads
    void begin (const vocalmap::VocalMapReader::Session* session, std::uint64_t follow, bool stopped, const SidechainVocal* side) noexcept;

    bool frameAt (std::int64_t songSample, vocalmap::VocalFrame& out) const noexcept override;

    const Hits& hits() const noexcept { return got; }   // counted since the plugin started
    bool sidechainLeads() const noexcept { return sideLeads; }

private:
    const vocalmap::VocalMapReader::Session* session = nullptr;
    const SidechainVocal* side = nullptr;
    std::uint64_t followed = 0;
    bool stoppedNow = false, sideLeads = false, liveFound = false;
    vocalmap::LiveFrame live;
    mutable Hits got;
};

// The status line's source: each hop's (where its frame came from, or none) counted with a time constant, the most
// counted shown, so a hop or two missing (a jump) does not make the line flicker
class StatusTally
{
public:
    static constexpr double seconds = 0.3;

    void prepare (double sampleRate, int hop) noexcept;
    void reset() noexcept;
    // A block's hops: how many came from each source (none included)
    void add (const std::array<long long, numSources>& hops) noexcept;
    Source now() const noexcept { return shown; }

private:
    double perHop = 0.99;
    std::array<double, numSources> tally {};
    Source shown = Source::none;
};
}
