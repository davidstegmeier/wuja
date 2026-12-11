#pragma once

#include "link/LinkBoard.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// FROM SONG MAP (2026-12-09, F2): the family's song map, read from the link board as FELONY and LOCKDOWN publish it, for
// the plugins that follow it (MUGSHOT's LAND AT, EVICT's PATTERN). The same file in MUGSHOT (Liangu) and EVICT (evict):
// change it in both (MUGSHOT's link.drift compares them). No JUCE; message threads only, never the audio thread.
//
// The map is typed in FELONY or LOCKDOWN (MAP SHARE keeps theirs one map), or shown by EXHIBIT. Each slot that holds one:
//
//   kind=FELONY:   map (its text), map.on (1 / 0: FELONY's power button), map.rev   (Hong src/plugin/ExhibitBoard.cpp)
//   kind=LOCKDOWN: board=1, share, and while it sends: map, map.rev                  (lockdown src/link/Share.cpp)
//   kind=EXHIBIT:  board=1, map, map.rev                                             (Hong src/plugin/ExhibitBoard.cpp)
//
// with pid, the process they run in. The text is FELONY's SongMap::text(): "1:intro 17:build 33:drop 49:breakdown", read
// here with FELONY's own SongMap::parse and its section types (Hong src/dsp/SongMap.*, copied): DJ INTRO, INTRO, BUILD,
// DROP, BREAKDOWN, OUTRO, DJ OUTRO. Bar b starts at beat (b - 1) x beats per bar, as KAI and FELONY count bars.
//
// Which map: as MAP SHARE, only those in this process (one Cubase, one project). A FELONY whose map is switched off shows
// none. The map followed stays while it shows; when another's revision moves (an edit), that one is followed; at first,
// FELONY's before LOCKDOWN's before EXHIBIT's. A followed map that leaves the board is kept for `patience` reads (5 s at
// four reads a second), so a plugin loading late never makes a gap.
namespace wujiaudio::songmap
{
    // FELONY's section types, in its order (hong::SectionType)
    enum Type { djIntro = 0, intro, build, drop, breakdown, outro, djOutro, typeCount };
    const char* typeName (int type);              // "DJ INTRO", "INTRO", "BUILD", ...; "" for none
    int typeByName (const std::string&);          // FELONY's keys or names, any case, spaces, '_' and '-' ignored; -1

    // The sections with no kick in them: INTRO, BREAKDOWN and OUTRO (the quiet parts FELONY's DENSITY knows; DJ INTRO and
    // DJ OUTRO are the beat alone, for mixing)
    inline bool kickless (int type) noexcept { return type == intro || type == breakdown || type == outro; }

    struct Section
    {
        int type = drop;
        int bar = 0;
        bool operator== (const Section& o) const noexcept { return type == o.type && bar == o.bar; }
    };

    struct Map
    {
        static constexpr int maxSections = 16;
        static constexpr int maxBar = 9999;
        std::array<Section, maxSections> sections {};   // the first `count`, in the order of their bars, one a bar
        int count = 0;

        bool empty() const noexcept { return count == 0; }
        // A section at `bar`, in its place; one already there takes the type. Its index, or -1 (full, or not a bar)
        int add (int type, int bar) noexcept;
        // The section a song position (a bar, 1-based, fractional) is in; -1 before the first (or with none)
        int at (double bar) const noexcept;
        // FELONY's text ("1:intro 17:build 33:drop"), and back (FELONY's SongMap::parse: the first map's "drop=33" too;
        // anything else is left out)
        std::string text() const;
        static Map parse (const std::string&);
        bool operator== (const Map&) const noexcept;
        bool operator!= (const Map& o) const noexcept { return ! (*this == o); }
    };

    // A map on the board
    struct Shown
    {
        std::string kind;            // "FELONY", "LOCKDOWN" or "EXHIBIT"
        std::string name;            // the slot's name (a track, a project)
        std::uint64_t owner = 0;     // the slot's writer: tells two apart
        std::uint32_t pid = 0;
        int slot = 0;
        long long rev = 0;
        Map map;
    };

    // The maps the board shows (FELONY's while on, LOCKDOWN's while it sends, EXHIBIT's), ownSlot left out
    std::vector<Shown> shown (const std::vector<linkboard::Entry>&, int ownSlot = -1);

    // The follower's memory (see above)
    class Follower
    {
    public:
        static constexpr int patience = 20;

        // One read of the board: true while a map is followed (or kept); `out` its map, `from` who shows it
        // ("FELONY Master")
        bool update (const std::vector<Shown>&, std::uint32_t pid, Map& out, std::string& from);
        void forget();

    private:
        std::uint64_t followed = 0;
        bool following = false;
        int missing = 0;
        Map last;
        std::string lastFrom;
        std::map<std::uint64_t, long long> seen;
    };
}
