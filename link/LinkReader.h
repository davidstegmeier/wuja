#pragma once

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

// XIAO's reader of the family's link board (link/LinkBoard.h, WUJI's copy to the byte; docs/LINK.md): the song as WUJI and
// KAI show it there, for TUNE's LINK key source and CLEAR TO DROP's drop.
//
// - WUJI shows its FX LINK: its BUILD's LENGTH and placements and its DROP's placements, in beats from the song's start,
//   with its LINK group and its track (WUJI's link/BoardPublisher). XIAO's drops are KAI's: where each BUILD placement
//   ends and where each DROP placement starts. WUJI shows no key yet: the reader takes one from the fields docs/LINK.md
//   proposes for WUJI (key.root, key.scale, key.notes, key.a4) as soon as a WUJI shows them, and says so until then. KAI
//   shows nothing yet either: a KAI showing the text docs/LINK.md proposes for it (kind=KAI, drops) is a drop source too.
//   Another XIAO is one too (8 November 2026): its vocal map's text (kind=XIAO) carries `drops`, XIAO's own drops only
//   (its bars typed in, a CLEAR's landing), never what it read from LINK, so nothing echoes. This XIAO's own text is never
//   a source (setSelf()); an XIAO is never a key source.
// - Sources: a WUJI LINK group (its members share the key and the builds), a WUJI in no group by its track's name, a KAI by
//   its track's name, an XIAO by its name (its track's, or "XIAO <instance>"). Their ids are KAI's (sourceProperty in
//   KAI's WujiLink): "group:<NAME>", "track:<name>", "kai:<name>", and "xiao:<name>". The key and the drop each follow a
//   source of their own: AUTO keeps the one it followed, also while it is missing from the board for up to autoPatience
//   reads (a project loading, a host stalling); otherwise it takes the nearest that gives what is wanted (in this process,
//   then in another of this host's, then any), a LINK group before a lone WUJI, a WUJI before a KAI, a KAI before an XIAO,
//   then the board's order. Or the user picks one (pick()).
// - What a source gave last is kept (store / restore: saved with the song) and plays while the source shows nowhere, so a
//   project opened where WUJI isn't sounds as it was saved.
// - A text whose board version is not 1 (a newer WUJI or KAI) is left out and counted (Board::newer), so the window can
//   say why; another kind (a future plugin) is left out silently; a board laid out differently, or one this process may
//   not open, reads as no board (Status::noBoard).
//
// Threads: the message thread runs update() on a timer (4 Hz, like WUJI's publisher and KAI's reader), pick(), status()
// and board(). store() and restore() run on any thread but the audio thread. The audio thread calls read(), a seqlock on
// lock-free atomics: no lock, no allocation, no system call; it copies only when something changed (one atomic load
// otherwise). update() reads nothing while nothing wants the link (Wants), so an XIAO that never uses LINK never opens
// the board. No JUCE.
namespace xiao::link
{
inline constexpr int maxDrops = 16;      // WUJI's BUILD and DROP, eight placements each (KAI's maxLinkDrops)
inline constexpr int maxBuilds = 8;      // WUJI's BUILD placements (FX LINK's maxPlacements)
inline constexpr double maxBeats = 1.0e6; // WUJI shows nothing later (its BoardPublisher::maxBeats)
inline constexpr float minA4 = 430.0f, maxA4 = 450.0f, defaultA4 = 440.0f;   // WUJI's A4 range (dsp/Tuning.h)
inline constexpr int boardVersion = 1;   // the text's board=1: the field meanings this reader knows

// The scales the reader names, in TUNE's order (dsp/TuneScale.h, TuneScale): the first seven are WUJI's PROJECT KEY scales
// in WUJI's order (wuji::key::Scale), so WUJI's index and TUNE's agree. The tests check this table against TUNE's.
struct ScaleName
{
    const char* name;
    std::uint16_t notes;   // bit n: the note n semitones above the root
};
inline constexpr int numScales = 9;
inline constexpr int numWujiScales = 7;
extern const std::array<ScaleName, numScales> scales;
const char* rootName (int root) noexcept;   // "C", "C#" .. "B" (WUJI's names); "?" outside 0..11

// A key as a source shows it
struct Key
{
    int root = -1;              // 0 = C .. 11 = B; -1: no key
    std::uint16_t notes = 0;    // the scale's notes, bit n: n semitones above the root
    int scale = -1;             // index into scales (TuneScale's), -1: notes none of them has
    float a4 = defaultA4;       // the reference pitch, Hz

    bool valid() const noexcept { return root >= 0 && root < 12 && (notes & 1u) != 0; }
    bool operator== (const Key&) const = default;
};
std::string keyName (const Key&);   // "A MINOR", "F# PHRYGIAN DOM"; "CUSTOM" for notes no scale has; "" for no key

// What the audio thread gets (read()): plain values, copied whole
struct Song
{
    Key key;                                      // key.valid(): the followed WUJI's key, live or kept
    int numDrops = 0;
    std::array<double, maxDrops> drops {};        // song beats (quarter notes from the song's start), ascending, distinct
    double buildLength = 0.0;                     // WUJI's BUILD LENGTH in beats while it is placed, else 0
    int numBuilds = 0;
    std::array<double, maxBuilds> builds {};      // where each BUILD starts, song beats, ascending, distinct
    std::uint32_t generation = 0;                 // the hand-over this copy came from (0: none yet)

    // The first drop at or after `beats`, or -1
    double firstDropFrom (double beats) const noexcept;
    // How far into a BUILD `beats` is, 0 at its start to 1 at its end (its drop), or -1 outside every BUILD
    double buildProgress (double beats) const noexcept;
};

enum class Kind { wuji, kai, xiao };

// A source on the board, from one entry or several (a group's members)
struct Source
{
    std::string id;                 // "group:<NAME>", "track:<name>", "kai:<name>", "xiao:<name>"
    std::string name;               // the group's or the track's
    std::string host;               // the host it runs in
    Kind kind = Kind::wuji;
    bool isGroup = false, sameProcess = false, sameHost = false;
    int instances = 0;              // entries showing it
    Key key;                        // ! valid(): it shows no key (WUJI before key.*, KAI, or a key this reader can't read)
    double buildLength = 0.0;
    std::vector<double> builds, drops;
};

// What one read of the board found
struct Board
{
    std::vector<Source> sources;    // in the board's order
    int wujis = 0, kais = 0;        // entries read (a group's members counted one by one)
    int xiaos = 0;                  // other XIAOs' entries read (this XIAO's own left out)
    int newer = 0;                  // entries left out for a board version other than 1
    std::string newerVersion;       // the first of those versions
};

// This XIAO on the board, so its own text is never a source of its own: the slot it writes (-1: none), its process and
// its instance (a text with both, in any slot, is its own too)
struct Self
{
    int slot = -1;
    std::uint32_t process = 0, instance = 0;
};

// The sources the entries show (static, for the tests and the window's menu)
Board collect (const std::vector<wujiaudio::linkboard::Entry>&, std::uint32_t thisProcess, const std::string& thisHost,
               const Self& self = {});

// A source's key from its fields' text (key.root, key.scale, key.notes, key.a4): tolerant of names, indices and missing
// fields; ! valid() when they give no root or no scale
Key parseKey (const std::string& root, const std::string& scale, const std::string& notes, const std::string& a4);

class LinkReader
{
public:
    static constexpr int autoPatience = 20;   // board reads (5 s at 4 Hz) AUTO waits for its source to show again

    enum class Follow { key = 0, drop = 1 };
    enum class State { off, noBoard, none, live, kept };

    // What wants the board now: TUNE's key source on LINK, CLEAR TO DROP's drop from LINK, the window's source menu open
    struct Wants
    {
        bool key = false, drop = false, list = false;
    };

    // One follower's state, for the window
    struct Followed
    {
        State state = State::off;
        std::string source;             // the source followed, or the one the kept values came from (its name)
        std::string sourceId;
        std::string pick;               // the user's pick (empty: AUTO)
        bool pickMissing = false;       // the pick shows nowhere: what it gave last plays
        std::string message;            // what it does now and why (a tooltip)
    };

    struct Status
    {
        Followed key, drop;
        Key keyValue;                   // the key given now (live or kept)
        std::vector<double> drops;      // the drops given now
        int wujis = 0, kais = 0, xiaos = 0, newer = 0;
        std::string keyLabel;           // "LINK: WUJI · A MINOR", for the top bar and TUNE's key
        std::string dropLabel;          // "LINK: WUJI · BAR 33", for PERFORM's drop
    };

    // What the song keeps: the picks and what the sources gave last (state properties; empty: none)
    struct Saved
    {
        std::string keySource, dropSource, kept;
        bool operator== (const Saved&) const = default;
    };

    LinkReader() = default;

    // Message thread. The host's description (juce::PluginHostType), for "in another process of this host"
    void setHost (std::string description);
    // Message thread. This XIAO's own slot on the board and its instance, never a source of its own
    void setSelf (int slot, std::uint32_t process, std::uint32_t instance) noexcept { self = { slot, process, instance }; }
    // Message thread, on a timer: the board read when anything wants it, the followers moved on, the audio thread handed
    // what they give. The time signature is only for the labels' bar numbers (beats per bar, 4 for 4/4).
    void update (Wants, double beatsPerBar = 4.0);
    const Board& board() const noexcept { return found; }
    const Status& status() const noexcept { return now; }
    // Message thread: the user's pick of a source by id (empty: AUTO); an edit of the song the caller tells the host of
    void pick (Follow, const std::string& id);

    // Any thread but the audio thread
    Saved store() const;
    void restore (const Saved&);

    // Audio thread: the song into `out` when it changed since `out` was copied (false: `out` is as it was)
    bool read (Song& out) const noexcept;

    // The tests: this reader's locks, held while the guard lives (the audio thread's read() takes neither)
    [[nodiscard]] std::scoped_lock<std::mutex, std::mutex> holdLocks() { return std::scoped_lock (textLock, writing); }

    LinkReader (const LinkReader&) = delete;
    LinkReader& operator= (const LinkReader&) = delete;

private:
    struct Kept
    {
        std::string keyFrom, keyName, dropFrom, dropName;
        Key key;
        double buildLength = 0.0;
        std::vector<double> builds, drops;
        bool operator== (const Kept&) const = default;
    };
    static std::string toText (const Kept&);
    static Kept fromText (const std::string&);

    const Source* follow (Follow, const std::string& pickedId, const std::string& keptFrom, int& missedReads) const;
    void handOver (const Kept&);

    std::string host;
    Self self;
    Board found;
    Status now;
    Wants lastWants;
    double lastBeatsPerBar = 4.0;
    int missed[2] {};                  // board reads AUTO's source has been missing for (message thread)

    mutable std::mutex textLock;       // the picks and the kept text, between the message thread and the state calls
    std::string picked[2];
    std::string keptText;
    std::atomic<bool> restored { false };

    // The audio thread's copy: written by handOver (under `writing`, so update and restore never interleave), read without
    // a lock
    std::mutex writing;
    Song handed;                       // what handOver last wrote (at first: no song, as the atomics start), skipped again
    std::atomic<std::uint32_t> sequence { 0 };
    std::atomic<int> root { -1 }, scale { -1 }, numDrops { 0 }, numBuilds { 0 };
    std::atomic<std::uint32_t> notes { 0 };
    std::atomic<float> a4 { defaultA4 };
    std::atomic<double> buildLength { 0.0 };
    std::array<std::atomic<double>, maxDrops> drops {};
    std::array<std::atomic<double>, maxBuilds> builds {};

    static_assert (std::atomic<double>::is_always_lock_free && std::atomic<float>::is_always_lock_free
                   && std::atomic<int>::is_always_lock_free && std::atomic<std::uint32_t>::is_always_lock_free,
                   "the audio thread's copy must be lock-free");
};
}
