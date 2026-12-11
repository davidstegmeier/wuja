#pragma once

#include "SongMapPlace.h"   // beside this file: the plugin's namespace (WUJA_SONGMAP_NAMESPACE)

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace wujiaudio::linkboard
{
    struct Entry;
}

// FROM SONG MAP (F2): the family's song map, read from the link board, for CLEAR TO DROP's drops (SHIV's DROP FROM:
// SONG MAP, SCRAM's DROP FROM: MAP). Shared through wuja (link/f2/SongMapReader.*): the same file in SHIV and SCRAM, each
// naming its namespace in SongMapPlace.h beside it (this is <namespace>::link).
// The song map is typed in FELONY or LOCKDOWN, which show it on their slots and share it with each other (MAP SHARE:
// LOCKDOWN's link/Share.*, FELONY's SongMapLink.cpp and LockdownLink.cpp); every other plugin only follows it. Read
// exactly as they publish it, with their reading rules:
//
//   kind=FELONY, link=1 (or 1.x), map (FELONY's text: "1:intro 17:build 33:drop"), map.on (1: the map is on), map.rev
//   kind=LOCKDOWN, board=1 (or 1.x), share (send or both while it sends), and while it sends map, map.rev
//
// A FELONY whose map is off, a LOCKDOWN that doesn't send and a map without a DROP give nothing. The map's text is read as
// FELONY's SongMap::parse reads it: "bar:type" words, or the first map's "type=bar" (drop2, drop3 count as DROP), the
// type's spaces, dashes and underscores ignored, the bar 1 to 9999. Of the maps shown, the nearest is followed: in this
// process, then this host, then any; a FELONY before a LOCKDOWN (they share one map); then the board's order.
//
// What the map gave last is kept (store / restore: saved with the song) and plays while no map shows (a project still
// loading, FELONY not in it), so a project opened without FELONY drops where it did; nothing kept and none shown, the
// drops are none and the bars typed in play, as without the map.
//
// Threads: update() on the message thread (a timer, only while DROP FROM is SONG MAP or MAP: an instance that never uses it never
// reads the board); store(), restore() on any thread but the audio thread; read() on the audio thread, a seqlock on
// lock-free atomics. No JUCE.
namespace WUJA_SONGMAP_NAMESPACE::link
{
// The DROP sections' bars of a song map in FELONY's text, ascending, distinct
std::vector<int> songMapDrops (const std::string& text);

// A song map on the board
struct SongMapSource
{
    std::string kind;               // "FELONY" or "LOCKDOWN"
    std::string name, host, map;    // the track's name, the host, the map's text
    std::uint32_t pid = 0;
    bool sameProcess = false, sameHost = false;
    std::string label() const;      // "FELONY · MASTER", or the kind alone
};

// The song maps the board shows, on and shared (static, for the tests)
std::vector<SongMapSource> collectSongMaps (const std::vector<wujiaudio::linkboard::Entry>&, std::uint32_t thisProcess,
                                            const std::string& thisHost);

class SongMapReader
{
public:
    static constexpr int maxDrops = 16;

    void setHost (std::string description) { host = std::move (description); }

    // Message thread: the board read (wanted: DROP FROM is SONG MAP; nothing is read otherwise)
    void update (bool wanted);
    void update (const std::vector<wujiaudio::linkboard::Entry>&);   // the board's entries as read (the tests)
    std::string following() const;          // the map followed now ("" none: what was kept plays)
    std::vector<int> drops() const;         // the drops' bars given now (followed or kept)

    // Any thread but the audio thread: the drops kept with the song ("33 65": their bars; "" none)
    std::string store() const;
    void restore (const std::string&);

    // Audio thread: the drops' bars into out, ascending; their count (-1: caught mid-write, out as it was: keep the last)
    int read (std::array<int, maxDrops>& out) const noexcept;

private:
    void handOver (const std::vector<int>&);

    std::string host;
    mutable std::mutex lock;
    std::string followedLabel;
    std::vector<int> given;

    std::atomic<std::uint32_t> sequence { 0 };
    std::atomic<int> count { 0 };
    std::array<std::atomic<int>, maxDrops> bars {};
};
}
