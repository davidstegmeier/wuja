#pragma once

#include "link/VocalFrame.h"

#include <cstdint>
#include <memory>
#include <string>

// The vocal map (stage E, docs/VOCAL_MAP.md): XIAO's processed vocal along the song, one VocalFrame per hop, in shared
// memory, so XIAO CUT (the companion, on another track, maybe in another process) can read it at the song position it is
// about to output, whatever order the host runs the two tracks in.
//
// - One map per XIAO instance: on Windows the named mapping "Local\WujiAudio.XiaoVocalMap.<layoutVersion>.<pid>.<instance>"
//   (the user's session, backed by the page file, gone when the last process closes it), elsewhere the POSIX shared memory
//   object of that name ("/WujiAudio..."; a shorter "/WAXVM<v>.<pid>.<instance>" on macOS, whose names stop at 31 bytes).
//   Never the link board's own mapping: the board only shows where the map is (VocalMapReader.h: kind=XIAO), and a reader
//   finds a map by that name alone.
// - A name already there is never taken over: every plugin counts its instances from 1 in its own module, so two plugins
//   (SHIV and a WUJI sound map, or EVICT later) can ask for the same name in one host process, and on Windows a reader can
//   still hold the map of a writer that has gone. The writer then takes the first free of "<name>.2", "<name>.3" ... (up
//   to maxNames); the header keeps the instance it was asked for. So two writers never share a block.
// - The header: magic, layoutVersion, the sizes, the sample rate and the hop (hopFor), the writer's pid and instance, a
//   generation (counted up whenever the map is emptied), the writer's heartbeat (clockUs, once a block), the pass at the
//   tap, the newest song frame written, and how many live frames were written.
// - Song frames: capacity (2^17) slots, the frame for song position s in slot (s / hop) mod capacity: 11.6 minutes at
//   48 kHz before a slot is used again. A slot that holds another song position (a wrap, or never written) reads as none.
// - The live ring: liveCapacity (512) frames in the order written, each stamped with a running counter and the clock,
//   for a stopped transport (or a host that gives no position). Every frame goes into it, played or not.
// - Every slot is a seqlock on lock-free atomics (std::atomic_ref on plain integers in the shared memory). The writer
//   never waits; a reader whose copy tore tries again at most `retries` times, and then the frame counts as none.
//
// Threads:
// - Writer: open() and close() on the message thread (they allocate and make system calls); heartbeat() and write() on
//   XIAO's audio thread: no lock, no allocation, no system call.
// - View: open() on the message thread; its reads on any thread, lock-free.
// - The companion finds the maps on the link board and reads them through VocalMapReader (VocalMapReader.h).
//
// No JUCE.
namespace xiao::vocalmap
{
inline constexpr std::uint32_t mapMagic = 0x314d5658;   // "XVM1"
inline constexpr int capacity = 1 << 17;                 // song frames
inline constexpr int liveCapacity = 512;                 // live frames
inline constexpr int retries = 2;                        // a torn read tried again at most this often, then: none
inline constexpr int maxNames = 16;                      // names a writer tries: "<name>", "<name>.2" ... "<name>.16"

// The clock every stamp uses: microseconds of std::chrono::steady_clock. One clock for every process on this computer
// (QueryPerformanceCounter on Windows, CLOCK_MONOTONIC elsewhere), read without a system call, and it never jumps.
std::int64_t clockUs() noexcept;

// A new instance number in this process: 1, 2, 3 ... never used twice
std::uint32_t newInstance() noexcept;

// The map's name, as the board shows it (without Windows' "Local\")
std::string mapName (std::uint32_t pid, std::uint32_t instance);

// An XIAO's id across processes: its pid and its instance number
inline std::uint64_t xiaoId (std::uint32_t pid, std::uint32_t instance) noexcept
{
    return ((std::uint64_t) pid << 32) | instance;
}

// What a lookup found: the frame from the pass playing now at the tap (or a newer one), from an older pass (the last time
// that part of the song played), or none
enum class Found : std::uint8_t { none, current, older };

// A frame of the live ring with its stamps
struct LiveFrame
{
    VocalFrame frame;
    std::uint64_t counter = 0;   // the frame's number, from 0
    std::int64_t clockUs = 0;    // the writer's heartbeat when it was written (the block's start)
};

// A map's header as read
struct State
{
    bool valid = false;          // the header is this layout's and the writer has set it up
    double sampleRate = 0.0;
    int hop = 0;
    std::uint32_t pid = 0, instance = 0, generation = 0, pass = 0;
    std::int64_t heartbeatUs = 0;
    std::int64_t newestSong = -1;    // the newest song frame's songSample (-1: none yet)
    std::uint64_t liveCount = 0;     // live frames written (the newest is liveCount - 1)
};

namespace detail
{
    struct Layout;
    class Mapping;
}

//==============================================================================
// XIAO's side: one map, written by its audio thread
class Writer
{
public:
    Writer();
    ~Writer();

    // Message thread. A new map named for this process and instance (the first free name: name() says which), laid out
    // for the rate (its hop). Called again with the same instance: the map stays as it is when the rate is the same, and
    // is emptied (every frame, the generation counted up) for another rate. False when the shared memory can't be had (a
    // sandbox, or every name taken); the writer is then closed.
    bool open (std::uint32_t instance, double sampleRate);
    void close();
    bool isOpen() const noexcept { return layout != nullptr; }
    const std::string& name() const noexcept { return shownName; }
    int hop() const noexcept { return hopSize; }
    double sampleRate() const noexcept { return rate; }
    // The newest pass in the map: XIAO's tap carries on after it, so passes never go back in one map
    std::uint32_t lastPass() const noexcept { return pass; }

    // Audio thread. Once a block: the heartbeat, and the clock the block's live frames are stamped with
    void heartbeat (std::int64_t nowUs) noexcept;
    // A frame: into its song slot when it has a song position (a multiple of the hop), and into the live ring always
    void write (const VocalFrame&) noexcept;

    // Any thread: the header as it is
    State state() const noexcept;

    Writer (const Writer&) = delete;
    Writer& operator= (const Writer&) = delete;

private:
    void lay (double sampleRate, bool empty) noexcept;

    std::unique_ptr<detail::Mapping> mapping;
    detail::Layout* layout = nullptr;
    std::string shownName;
    std::uint32_t instanceId = 0;
    double rate = 0.0;
    int hopSize = 0;
    std::uint32_t pass = 0, generation = 0;
    std::uint64_t liveCount = 0;
    std::int64_t now = 0;
};

//==============================================================================
// One XIAO's map, read
class View
{
public:
    // Message thread: the map of that name, or null (not there, or laid out differently)
    static std::unique_ptr<View> open (const std::string& name);
    ~View();

    // Any thread, lock-free
    State state() const noexcept;
    // The frame for the hop holding songSample, as the header `s` (read just before) has the map
    Found lookup (std::int64_t songSample, const State& s, VocalFrame& out) const noexcept;
    // The live frame with that counter (false: overwritten, not written yet, or torn on every try)
    bool live (std::uint64_t counter, LiveFrame& out) const noexcept;
    bool newestLive (LiveFrame& out) const noexcept;

    View (const View&) = delete;
    View& operator= (const View&) = delete;

private:
    View() = default;
    std::unique_ptr<detail::Mapping> mapping;
    const detail::Layout* layout = nullptr;
};
} // namespace xiao::vocalmap

