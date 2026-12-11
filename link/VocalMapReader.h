#pragma once

#include "link/VocalMap.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace wujiaudio::linkboard
{
    struct Entry;
}

// How the companion finds the vocal maps (stage E, docs/VOCAL_MAP.md): every XIAO shows its map on the family's link
// board (link/LinkBoard.h, its own text, kind=XIAO, four times a second from its message thread, as WUJI shows its FX
// LINK), and VocalMapReader opens the maps it finds there and reads them for the companion's audio thread.
//
// - boardText / fromBoard: an XIAO's text. XIAO's own LinkReader leaves it out (it takes kind=WUJI and kind=KAI only).
// - VocalMapReader::update() (message thread, about 4 Hz) reads the board, opens the map of every XIAO at the
//   companion's rate (up to maxXiaos), and closes those gone from the board.
// - The audio thread reads through a Session (one per block): the set of open maps is handed over in one of two
//   pre-allocated tables, swapped with an atomic; the audio thread marks the table it is in (a hazard), and a closed map
//   is freed only once the audio thread can no longer be in a table that holds it. No lock, no allocation, no wait.
// - lookup() combines every LEAD XIAO (each band the loudest of them, voiced the surest) or reads the one followed, by its
//   id, whatever its role. A DOUBLE or BACKING is left out of the combined vocal (since 8 November 2026): the instruments
//   make room for the lead, not again for the voices behind it.
//
// No JUCE.
namespace xiao::vocalmap
{
inline constexpr int maxXiaos = 16;   // the most maps one reader follows

// What an XIAO's vocal is in the song (its ROLE, docs/EXTRAS.md "ROLE"; the processor's VocalRole, value for value). On the
// board as role=lead|double|backing since 8 November 2026; an XIAO from before shows none and counts as LEAD
enum class Role : std::uint8_t { lead = 0, double_, backing, adlib };   // adlib appended 9 December 2026 (a reader from before reads it as lead)
const char* roleText (Role) noexcept;

// What an XIAO shows on the board
struct Published
{
    std::uint32_t pid = 0, instance = 0;
    std::string host;              // the host's description
    std::string track;             // the host's track name ("" when the host gives none)
    std::string tag;               // 4 hex digits naming it while there is no track name ("" : its instance number)
    std::string map;               // the map's name (mapName)
    int version = layoutVersion;   // the map's layout (VocalFrame.h)
    double sampleRate = 0.0;
    int hop = 0;
    std::uint32_t pass = 0;        // the pass at XIAO's tap
    std::int64_t position = -1;    // the newest song frame written (-1: none)
    // XIAO's own drops for the family (docs/LINK.md, "XIAO's drops"), song beats, ascending, distinct, at most
    // maxPublishedDrops: CLEAR TO DROP's bars typed in, and a CLEAR's landing from its press. Never drops read from LINK
    std::vector<double> drops;
    Role role = Role::lead;        // its ROLE (none on the board: LEAD)

    std::uint64_t id() const noexcept { return xiaoId (pid, instance); }
    std::string name() const;      // the track's name (at most 128 bytes), or "XIAO <tag>" (as KAI: "KAI <4 hex>"), or
                                   // "XIAO <instance>" without a tag
};
inline constexpr int maxPublishedDrops = 16;   // KAI's maxLinkDrops, what a reader of the board takes

// The text (linkboard::format's): kind=XIAO, board=1, pid, host, instance, name, track, map, map.version, rate, hop, pass,
// position, drops (empty when there are none; added 8 November 2026: the board stays board=1, fields are only added),
// role (lead, double or backing; added the same day: none, or a word it does not know, reads as lead)
std::string boardText (const Published&);
// An entry's text as an XIAO's: false for another kind, another map version, or fields that don't read
bool fromBoard (const std::string& text, Published& out);

class VocalMapReader
{
public:
    VocalMapReader();
    ~VocalMapReader();

    // Message thread: the companion's rate; an XIAO at another rate is listed, not opened (0: any rate)
    void setSampleRate (double sampleRate) { rate = sampleRate; }

    // Message thread, about 4 Hz: the board read, every XIAO on it found, their maps opened, the gone ones closed
    void update();
    void update (const std::vector<wujiaudio::linkboard::Entry>&);   // the board's entries as read (the tests)

    // Message thread: every XIAO the last update found, in the board's order
    struct Xiao
    {
        Published shown;
        bool open = false;    // its map is open (false: another rate, or the map could not be opened yet)
    };
    const std::vector<Xiao>& xiaos() const noexcept { return found; }
    int openMaps() const noexcept { return (int) owned.size(); }
    int retiredMaps() const noexcept { return (int) retired.size(); }   // closed, not freed yet (the tests)

    // What a lookup gives
    struct Result
    {
        VocalFrame frame;            // the vocal there (all XIAOs combined, or the one followed)
        Found found = Found::none;   // current: every XIAO that gave a frame gave its current pass's; older: one gave an older
        int sources = 0;             // how many XIAOs gave a frame
    };

    // The audio thread's look at the maps, one per block, alive while it reads: no lock, no allocation, and the maps it
    // sees stay open while it lives. One thread at a time (the companion's audio thread).
    class Session
    {
    public:
        explicit Session (const VocalMapReader&) noexcept;
        ~Session();

        int maps() const noexcept { return count; }
        // The vocal at songSample (the companion's rate): follow 0 combines every LEAD XIAO (each band the loudest of them,
        // voiced the surest, the level and the pitch the loudest one's); follow = an XIAO's id (xiaoId) reads it alone,
        // whatever its role
        Result lookup (std::int64_t songSample, std::uint64_t follow = 0) const noexcept;
        // The newest live frame no older than maxAgeUs by the clock (clockUs), combined as lookup() combines; false: none
        bool newestLive (std::int64_t maxAgeUs, LiveFrame& out, std::uint64_t follow = 0) const noexcept;
        // A map's header as this session read it (k < maps())
        const State& state (int k) const noexcept { return states[(size_t) k]; }
        std::uint64_t id (int k) const noexcept { return ids[(size_t) k]; }
        bool lead (int k) const noexcept { return leads[(size_t) k]; }   // a LEAD XIAO: in follow 0's combined vocal
        // Whether map k is read for follow (0: every LEAD XIAO; else the one of that id, whatever its role)
        bool followed (int k, std::uint64_t follow) const noexcept
        {
            return follow == 0 ? leads[(size_t) k] : ids[(size_t) k] == follow;
        }

        Session (const Session&) = delete;
        Session& operator= (const Session&) = delete;

    private:
        const VocalMapReader& reader;
        int count = 0;
        std::array<const View*, maxXiaos> views {};
        std::array<std::uint64_t, maxXiaos> ids {};
        std::array<bool, maxXiaos> leads {};
        std::array<State, maxXiaos> states {};
    };

    VocalMapReader (const VocalMapReader&) = delete;
    VocalMapReader& operator= (const VocalMapReader&) = delete;

private:
    struct Table
    {
        int count = 0;
        std::array<const View*, maxXiaos> views {};
        std::array<std::uint64_t, maxXiaos> ids {};
        std::array<bool, maxXiaos> leads {};
    };
    struct Owned
    {
        std::uint64_t id = 0;
        std::string name;
        std::unique_ptr<View> view;
        bool lead = true;              // its ROLE is LEAD (the table is swapped when one changes)
    };

    double rate = 0.0;
    std::vector<Xiao> found;
    std::vector<Owned> owned;          // the maps open now (in the live table)
    std::vector<Owned> retired;        // closed, maybe still in the other table: freed once the audio thread is out of it
    bool unpublished = false;          // a ROLE changed in owned while the spare table was held: the table still to swap

    // Two tables: the audio thread reads tables[current]; the message thread writes the other, then swaps. reading is the
    // audio thread's hazard: the table it is in (-1: none).
    std::array<Table, 2> tables {};
    std::atomic<int> current { 0 };
    mutable std::atomic<int> reading { -1 };
};
} // namespace xiao::vocalmap
