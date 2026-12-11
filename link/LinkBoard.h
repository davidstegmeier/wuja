#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// The LINK BOARD: how Wuji Audio's plugins see each other across plugin binaries and host processes. WUJI's LINK groups
// live in one binary's memory (WUJI's link/Link.h), so KAI, a binary of its own, can't join them; the board is a small
// block of named shared memory on this computer that every instance of every plugin can open, in any process of the
// user's session (a host that runs each plugin in a process of its own included).
//
// - A writer (an instance with something to show) holds one slot and keeps its text there: "key=value" lines (format,
//   parse), "kind" saying which plugin wrote it. It rewrites the text when it changes and stamps the slot on every
//   publish, at least once a second; a slot not stamped for staleMs (its process died) is free again. A slot just taken
//   is emptied before it looks live, so it never shows the last owner's text under the new one.
// - Readers take every live slot's text. Neither ever runs on the audio thread: a reader hands its audio thread what it
//   needs itself.
// - The memory: on Windows the mapping "Local\WujiAudio.LinkBoard.1" (the user's session, backed by the page file, gone
//   when the last instance closes it), elsewhere the POSIX shared memory object "/WujiAudio.LinkBoard.1". Each slot is a
//   seqlock on lock-free atomics, so a writer in one process never waits for a reader in another. A writer takes the
//   seqlock with a compare-and-swap and checks that it still owns the slot before it writes, and every text ends in a
//   check line (its FNV-1a): a writer that stalled past staleMs and resumed in a slot another one has taken can at worst
//   tear that text, readers leave a torn text out, and its owner writes it again on its next publish.
//
// This file and LinkBoard.cpp are the same in WUJI (src/link/) and KAI (src/plugin/): change them in both, and give the
// board a new name (".2") for any change to the layout.
namespace wujiaudio::linkboard
{
    inline constexpr int numSlots = 64;
    inline constexpr int textBytes = 2000;            // a slot's text at most: a longer one is not published
    inline constexpr std::int64_t staleMs = 10000;    // a slot not stamped for this long is free

    // "key=value" lines, in key order. format drops '=' and line breaks from keys and line breaks from values.
    using Fields = std::map<std::string, std::string>;
    std::string format (const Fields&);
    Fields parse (const std::string&);

    std::uint32_t processId();
    std::int64_t nowMs();    // the system clock in ms since 1970: one clock for every process

    // Whether the board could be opened in this process (a sandbox may refuse the shared memory)
    bool available();

    // A board of its own for a test, so the test never meets the plugins running
    // on this computer. Only before anything in the process opens the board (the first call of available, read or a
    // Writer's publish): false after.
    bool useTestBoard (const std::string& name);
    // The POSIX shm_open name for a test board ("/WujiTest.<16 hex FNV-1a>", 26 chars, within macOS's 31-char limit)
    std::string posixTestBoardName (const std::string& name);

    // One writer's slot, used from one thread (its instance's message thread): taken on the first publish, freed by
    // withdraw or the destructor
    class Writer
    {
    public:
        Writer() = default;
        ~Writer() { withdraw(); }

        // Shows the text (rewritten when it changed or the slot no longer holds it) and stamps the slot. False while the
        // board can't be opened or is full, or the text with its check line is longer than textBytes.
        bool publish (const std::string& text);
        void withdraw();
        int slot() const noexcept { return index; }

        Writer (const Writer&) = delete;
        Writer& operator= (const Writer&) = delete;

    private:
        std::uint64_t token = 0;   // this writer's mark in the slot's owner: new for every writer
        int index = -1;
        bool written = false;
        std::string last;
    };

    struct Entry
    {
        int slot = 0;
        std::uint64_t owner = 0;   // tells writers apart
        std::string text;
    };

    // Every live slot's text (its check line taken off), in slot order (any thread but the audio thread). A text that
    // fails its check line is left out. Empty when the board can't be opened.
    std::vector<Entry> read();
}
