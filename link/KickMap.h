#pragma once

#include <cstdint>
#include <memory>
#include <string>

// The KICK MAP: where a plugin's kicks fall along the song, in shared memory, so a plugin on another track (EVICT's
// duck), maybe in another process, can follow them with no sidechain routing, whatever order the host runs the two
// tracks in. LIANGU writes one for its KICK pads; WUJI's kick lane can write the same (EVICT-PLAN.md, stage D).
//
// - One map per writer: on Windows the named mapping "Local\WujiAudio.KickMap.<layoutVersion>.<pid>.<instance>" (the
//   user's session, backed by the page file, gone when the last process closes it), elsewhere the POSIX shared memory
//   object "/WujiAudio.KickMap..." ("/WAKM<v>.<pid>.<instance>" on macOS, whose names stop at 31 bytes). The link board
//   only says where the map is: the writer's text carries "kickmap=<name>", and a reader finds a map by that name alone.
// - A name already there is never taken over: every plugin counts its instances from 1 in its own module, so MUGSHOT, WUJI
//   and EVICT (or a plugin's VST3 beside its CLAP) can ask for the same name in one host process, and on Windows a reader
//   can still hold the map of a writer that has gone. The writer then takes the first free of "<name>.2", "<name>.3" ...
//   (up to maxNames); the header keeps the instance it was asked for. So two writers never share a block.
// - Cells: the song cut into cellsPerBeat cells a quarter note, capacity of them (4096 quarter notes, 27 minutes at 150
//   BPM), cell c in slot c mod capacity. A cell holds up to two hits (a flam), each with its song position, velocity and
//   the kick's two lengths: the punch (until the tail takes over, or the dive ends) and the whole kick (until it falls
//   away or the next hit cuts it), in seconds as played (PITCH included). A cell keeps the song position it was written
//   for, so a slot that holds another one (a wrap, or never written) reads as no hit.
// - Passes: the writer marks every cell its blocks play, and a cell from an older pass (before a jump, a loop's wrap, a
//   stop) is emptied the first time this pass reaches it, then takes this pass's hits. So a reader always finds what
//   played there last: on a loop's second time round it sees each kick before it plays (AHEAD), and a kick taken out of
//   the part goes once the writer has played past it.
// - The header: magic, the layout, the sizes, the writer's pid and instance, its heartbeat (once a block), its tempo,
//   where it plays and whether it does.
// - Every cell is a seqlock on lock-free 64-bit words (std::atomic_ref on plain integers in the shared memory). The
//   writer never waits; a reader whose copy tore tries again at most `retries` times, then the cell counts as empty.
//
// Threads: Writer::open and close, View::open on a message thread (they allocate and make system calls); the writer's
// block and hit on its audio thread, the view's reads on any thread: no lock, no allocation, no system call.
//
// No JUCE. This file and KickMap.cpp are the same in LIANGU and EVICT (src/link/): change them in both, and give the map
// a new layoutVersion for any change to its layout.
namespace wujiaudio::kickmap
{
inline constexpr std::uint32_t mapMagic = 0x314d4b57;   // "WKM1"
inline constexpr std::uint32_t layoutVersion = 1;
inline constexpr int cellsPerBeat = 16;                  // a cell is a 64th note
inline constexpr int capacity = 1 << 16;                 // cells: 4096 quarter notes
inline constexpr int hitsPerCell = 2;
inline constexpr int retries = 2;
inline constexpr int maxNames = 16;                      // names a writer tries: "<name>", "<name>.2" ... "<name>.16"

// The clock every heartbeat uses: microseconds of std::chrono::steady_clock, one clock for every process on this computer
std::int64_t clockUs() noexcept;

// A new instance number in this process: 1, 2, 3 ... never used twice
std::uint32_t newInstance() noexcept;

// The map's name as the board shows it (without Windows' "Local\")
std::string mapName (std::uint32_t pid, std::uint32_t instance);

struct Hit
{
    double ppq = 0.0;            // the hit's song position, quarter notes
    float velocity = 1.0f;       // 0 .. 1
    float punchSeconds = 0.0f;   // until the punch has gone (the tail takes over): a lead needs room this long
    float kickSeconds = 0.0f;    // until the kick has gone: the low end needs room this long
};

// A map's header as read
struct State
{
    bool valid = false;             // the header is this layout's and its writer has set it up
    std::uint32_t pid = 0, instance = 0;
    std::int64_t heartbeatUs = 0;   // the writer's last block
    double bpm = 0.0;               // its tempo then
    double ppq = 0.0;               // where its last block started
    bool playing = false;
};

namespace detail
{
    class Mapping;
}

// The writer's side: one map, written by its audio thread
class Writer
{
public:
    Writer();
    ~Writer();

    // Message thread: a new, empty map named for this process and instance (the first free name: name() says which).
    // False when the shared memory can't be had (a sandbox, or every name taken); the writer is then closed and block()
    // and hit() do nothing.
    bool open (std::uint32_t instance);
    void close();
    bool isOpen() const noexcept { return words != nullptr; }
    const std::string& name() const noexcept { return shownName; }

    // Audio thread, once a block before its hits: the heartbeat, the tempo, and the song from ppqStart up to ppqEnd
    // marked as played in this pass. `jumped`: the song did not carry on from the last block (a start, a loop's wrap, a
    // locate), so a new pass begins. Stopped, no cell is marked.
    void block (double ppqStart, double ppqEnd, double bpm, bool playing, bool jumped) noexcept;
    // Audio thread: a hit within the last block()'s span, into its cell (a third hit in one cell is left out)
    void hit (const Hit&) noexcept;

    Writer (const Writer&) = delete;
    Writer& operator= (const Writer&) = delete;

private:
    std::unique_ptr<detail::Mapping> mapping;
    std::uint64_t* words = nullptr;
    std::string shownName;
    std::uint32_t pass = 0;
    bool playingNow = false;
};

// One writer's map, read
class View
{
public:
    // Message thread: the map of that name, or null (not there, or another layout)
    static std::unique_ptr<View> open (const std::string& name);
    ~View();

    State state() const noexcept;
    // The hits from song position `from` up to (not at) `to`, in song order, at most `max` of them; their count
    int hits (double from, double to, Hit* out, int max) const noexcept;

    View (const View&) = delete;
    View& operator= (const View&) = delete;

private:
    View() = default;
    std::unique_ptr<detail::Mapping> mapping;
    const std::uint64_t* words = nullptr;
};
}
