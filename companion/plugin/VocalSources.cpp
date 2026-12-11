#include "companion/plugin/VocalSources.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace xiao::cut
{
void SidechainVocal::prepare (double sampleRate)
{
    const double sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    analyser.prepare (sr);
    analyser.setVoicing (true);   // the vocal's own voicing: the carve cuts only while it sings
    hopSize = vocalmap::hopFor (sr);
    shift = std::countr_zero ((unsigned) hopSize);
    holdSamples = (std::int64_t) std::lround (holdSeconds * sr);
    gathered.assign ((size_t) hopSize, 0.0f);
    reset();
}

void SidechainVocal::reset() noexcept
{
    analyser.reset();
    filled = 0;
    hopSong = 0;
    holdLeft = 0;
    lastLevel = vocalmap::floorDb;
    for (auto& f : ring)
    {
        f = {};
        f.songSample = std::numeric_limits<std::int64_t>::min();
    }
}

void SidechainVocal::none (int n) noexcept
{
    holdLeft = std::max<std::int64_t> (0, holdLeft - std::max (0, n));
    filled = 0;
}

void SidechainVocal::push (const float* left, const float* right, int n, std::int64_t songSample) noexcept
{
    if (left == nullptr)
    {
        none (n);
        return;
    }
    holdLeft = std::max<std::int64_t> (0, holdLeft - std::max (0, n));
    const std::int64_t mask = hopSize - 1;
    for (int i = 0; i < n; ++i)
    {
        const std::int64_t song = songSample + i;
        if (filled > 0 && song != hopSong + filled)
            filled = 0;   // not the next sample of the hop (a jump): the hop is left out
        if (filled == 0)
        {
            if ((song & mask) != 0)
                continue;   // waiting for the next hop on the grid
            hopSong = song;
        }
        const float l = left[i], r = right != nullptr ? right[i] : l;
        const float mid = 0.5f * (l + r);
        gathered[(size_t) filled] = std::isfinite (mid) ? mid : 0.0f;
        if (++filled < hopSize)
            continue;
        filled = 0;
        auto& f = ring[(size_t) ((hopSong >> shift) & (ringHops - 1))];
        f = {};
        analyser.analyse (gathered.data(), f);
        f.songSample = hopSong;
        f.pass = 1;
        lastLevel = f.levelDb;
        if (f.levelDb >= activeDb)
            holdLeft = holdSamples;
    }
}

bool SidechainVocal::frameAt (std::int64_t songSample, vocalmap::VocalFrame& out) const noexcept
{
    const std::int64_t start = (songSample >> shift) << shift;   // the hop holding it (floor, below zero too)
    const auto& f = ring[(size_t) ((songSample >> shift) & (ringHops - 1))];
    if (f.songSample != start)
        return false;
    out = f;
    return true;
}

//==============================================================================
void LinkVocal::begin (const vocalmap::VocalMapReader::Session* s, std::uint64_t follow, bool stopped, const SidechainVocal* sidechain) noexcept
{
    session = s;
    followed = follow;
    stoppedNow = stopped;
    side = sidechain;
    sideLeads = side != nullptr && side->active();
    liveFound = false;
    if (stoppedNow && ! sideLeads && session != nullptr)
        liveFound = session->newestLive (liveMaxAgeUs, live, followed);   // once a block: every position asked gets it
}

bool LinkVocal::frameAt (std::int64_t songSample, vocalmap::VocalFrame& out) const noexcept
{
    if (sideLeads)
    {
        if (! side->frameAt (songSample, out))
            return false;
        ++got.sidechain;
        return true;
    }
    if (session == nullptr)
        return false;
    if (stoppedNow)
    {
        if (! liveFound)
            return false;
        out = live.frame;
        ++got.ring;
        return true;
    }
    const auto r = session->lookup (songSample, followed);
    if (r.found == vocalmap::Found::none)
        return false;
    out = r.frame;
    ++(r.found == vocalmap::Found::current ? got.current : got.older);
    return true;
}

//==============================================================================
void StatusTally::prepare (double sampleRate, int hop) noexcept
{
    const double hopsPerSecond = (sampleRate > 0.0 ? sampleRate : 48000.0) / std::max (1, hop);
    perHop = std::exp (-1.0 / (seconds * hopsPerSecond));
    reset();
}

void StatusTally::reset() noexcept
{
    tally.fill (0.0);
    shown = Source::none;
}

void StatusTally::add (const std::array<long long, numSources>& hops) noexcept
{
    long long count = 0;
    for (const auto h : hops)
        count += h;
    if (count <= 0)
        return;
    const double keep = std::pow (perHop, (double) count);
    double best = -1.0;
    for (int s = 0; s < numSources; ++s)
    {
        auto& t = tally[(size_t) s];
        t = t * keep + (double) hops[(size_t) s];
        if (t > best)
        {
            best = t;
            shown = (Source) s;
        }
    }
}
}
