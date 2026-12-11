#include "LinkBoard.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <utility>

#if defined (_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <fcntl.h>
 #include <sys/mman.h>
 #include <sys/stat.h>
 #include <unistd.h>
#endif

namespace wujiaudio::linkboard
{
namespace
{
    constexpr std::uint32_t magic = 0x31424c57;   // "WLB1"
    constexpr int textWords = (textBytes + 7) / 8;
    constexpr const char* boardName = "WujiAudio.LinkBoard.1";

    // Every text ends in "check=<8 hex digits>\n": the FNV-1a of what comes before it
    constexpr const char* checkKey = "check=";
    constexpr size_t checkKeyBytes = 6, checkLineBytes = checkKeyBytes + 8 + 1;

    // The shared memory, as every process lays it out. Plain integers, reached only through std::atomic_ref: the
    // memory is made by the system (zeroed), never constructed by any one process.
    struct Slot
    {
        std::uint64_t owner;      // 0: free, else the writer's token
        std::int64_t stamp;       // nowMs() at the owner's last publish (0: none since the slot was taken or given back)
        std::uint32_t sequence;   // odd while the text is being written
        std::uint32_t length;     // the text's bytes
        std::uint64_t words[textWords];
    };

    struct Layout
    {
        std::uint32_t magic, slotBytes, slots, reserved[13];
        Slot slot[numSlots];
    };

    static_assert (std::atomic_ref<std::uint64_t>::is_always_lock_free && std::atomic_ref<std::int64_t>::is_always_lock_free
                   && std::atomic_ref<std::uint32_t>::is_always_lock_free,
                   "the board's atomics must be lock-free to be shared between processes");
    static_assert (sizeof (Slot) % 8 == 0 && offsetof (Layout, slot) % 8 == 0);

    template <typename T>
    std::atomic_ref<T> at (T& value) noexcept { return std::atomic_ref<T> (value); }

    constexpr auto boardBytes = sizeof (Layout);

    // A test's mapping name, set before the board is first opened
    std::string& testMappingName()
    {
        static std::string suffix;
        return suffix;
    }

    std::atomic<bool>& boardOpened()
    {
        static std::atomic<bool> opened { false };
        return opened;
    }

    // The board, mapped once per binary on first use and kept until the binary is unloaded
    class Mapping
    {
    public:
        explicit Mapping (const std::string& testName)
        {
           #if defined (_WIN32)
            const std::string name = testName.empty() ? boardName : testName;
            const std::wstring wide = L"Local\\" + std::wstring (name.begin(), name.end());   // the name is ASCII
            handle = CreateFileMappingW (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, (DWORD) boardBytes, wide.c_str());
            if (handle == nullptr)
                return;
            view = MapViewOfFile (handle, FILE_MAP_ALL_ACCESS, 0, 0, boardBytes);
            if (view == nullptr)
            {
                CloseHandle (handle);
                handle = nullptr;
                return;
            }
           #else
            path = testName.empty() ? "/" + std::string (boardName) : testName;
            unlinkOnClose = ! testName.empty();   // a test's board goes with its process
            const int fd = shm_open (path.c_str(), O_RDWR | O_CREAT, 0600);
            if (fd < 0)
                return;
            struct stat info {};
            if (fstat (fd, &info) == 0 && info.st_size < (off_t) boardBytes)
                (void) ftruncate (fd, (off_t) boardBytes);   // another process may have just done it: checked again below
            if (fstat (fd, &info) != 0 || info.st_size < (off_t) boardBytes)
            {
                close (fd);
                return;
            }
            void* mapped = mmap (nullptr, boardBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            close (fd);
            if (mapped == MAP_FAILED)
                return;
            view = mapped;
           #endif

            // The first process to open it writes the header; any other finds it written (or writes the same)
            auto* l = static_cast<Layout*> (view);
            if (at (l->magic).load (std::memory_order_acquire) == 0)
            {
                at (l->slotBytes).store ((std::uint32_t) sizeof (Slot), std::memory_order_relaxed);
                at (l->slots).store ((std::uint32_t) numSlots, std::memory_order_relaxed);
                at (l->magic).store (magic, std::memory_order_release);
            }
            if (at (l->magic).load (std::memory_order_acquire) == magic
                && at (l->slotBytes).load (std::memory_order_relaxed) == sizeof (Slot)
                && at (l->slots).load (std::memory_order_relaxed) == (std::uint32_t) numSlots)
                layout = l;
        }

        ~Mapping()
        {
           #if defined (_WIN32)
            if (view != nullptr)
                UnmapViewOfFile (view);
            if (handle != nullptr)
                CloseHandle (handle);
           #else
            if (view != nullptr)
                munmap (view, boardBytes);
            if (unlinkOnClose)
                shm_unlink (path.c_str());
           #endif
        }

        Layout* get() const noexcept { return layout; }

        Mapping (const Mapping&) = delete;
        Mapping& operator= (const Mapping&) = delete;

    private:
        void* view = nullptr;
        Layout* layout = nullptr;   // null unless the header is this layout's
       #if defined (_WIN32)
        HANDLE handle = nullptr;
       #else
        std::string path;
        bool unlinkOnClose = false;
       #endif
    };

    Layout* board()
    {
        static Mapping mapping ([]
        {
            boardOpened().store (true);
            return testMappingName();
        }());
        return mapping.get();
    }

    std::uint64_t newToken()
    {
        static std::atomic<std::uint64_t> counter { 0 };
        std::random_device device;
        std::uint64_t t = ((std::uint64_t) device() << 32) ^ device();
        t ^= ((std::uint64_t) processId() << 40) ^ (std::uint64_t) nowMs() ^ (++counter * 0x9e3779b97f4a7c15ull);
        return t != 0 ? t : 1;
    }

    bool isStale (std::int64_t stamp, std::int64_t now) noexcept
    {
        return now - stamp > staleMs || stamp - now > staleMs;   // a stamp from the future: a clock set back
    }

    std::uint32_t fnv1a (const char* data, size_t size) noexcept
    {
        std::uint32_t h = 2166136261u;
        for (size_t i = 0; i < size; ++i)
        {
            h ^= (std::uint8_t) data[i];
            h *= 16777619u;
        }
        return h;
    }

    std::string withCheck (const std::string& text)
    {
        char line[checkLineBytes + 1];
        std::snprintf (line, sizeof (line), "%s%08x\n", checkKey, (unsigned) fnv1a (text.data(), text.size()));
        return text + line;
    }

    // A text as read: whole (its check line matches) or torn. The check line comes off; a text without one (a writer
    // from before the check lines) is taken as it is.
    bool verify (std::string& text)
    {
        if (text.size() < checkLineBytes || text.back() != '\n')
            return true;
        const auto lineAt = text.size() - checkLineBytes;
        if ((lineAt > 0 && text[lineAt - 1] != '\n') || text.compare (lineAt, checkKeyBytes, checkKey) != 0)
            return true;
        const auto expected = std::strtoul (text.substr (lineAt + checkKeyBytes, 8).c_str(), nullptr, 16);
        if (fnv1a (text.data(), lineAt) != (std::uint32_t) expected)
            return false;
        text.resize (lineAt);
        return true;
    }

    // The slot's text, read as readers read it: false while it is being written or it changed under the copy
    bool copyText (Slot& s, std::uint64_t owner, std::string& text) noexcept
    {
        const auto before = at (s.sequence).load (std::memory_order_acquire);
        if ((before & 1u) != 0)
            return false;
        const auto length = std::min<std::uint32_t> (at (s.length).load (std::memory_order_relaxed), (std::uint32_t) textBytes);
        std::uint64_t words[textWords];
        for (int w = 0; w < textWords; ++w)
            words[w] = at (s.words[w]).load (std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_acquire);
        if (at (s.sequence).load (std::memory_order_relaxed) != before || at (s.owner).load (std::memory_order_relaxed) != owner)
            return false;
        text.assign (reinterpret_cast<const char*> (words), length);
        return true;
    }

    enum class Write { done, busy, lost };

    // Writes the text under the slot's seqlock, for the writer holding `token`. The seqlock is taken with a
    // compare-and-swap (even to odd), so two writers never write at once; `force` (a slot just taken from a writer that
    // stopped stamping it) steps past a sequence left odd by a writer that died in the middle of its text. busy: another
    // writer is writing (try again on the next publish); lost: the slot is someone else's now.
    Write writeText (Slot& s, const std::string& text, std::uint64_t token, bool force) noexcept
    {
        auto sequence = at (s.sequence).load (std::memory_order_relaxed);
        std::uint32_t mine = 0;
        for (;;)
        {
            if ((sequence & 1u) != 0 && ! force)
                return Write::busy;
            mine = sequence + ((sequence & 1u) != 0 ? 2u : 1u);   // odd either way: being written, by this writer
            if (at (s.sequence).compare_exchange_weak (sequence, mine, std::memory_order_acquire, std::memory_order_relaxed))
                break;
        }
        std::atomic_thread_fence (std::memory_order_release);
        const bool owned = at (s.owner).load (std::memory_order_acquire) == token;
        if (owned)
        {
            std::uint64_t words[textWords] {};
            std::memcpy (words, text.data(), std::min (text.size(), (size_t) textBytes));
            for (int w = 0; w < textWords; ++w)
                at (s.words[w]).store (words[w], std::memory_order_relaxed);
            at (s.length).store ((std::uint32_t) std::min (text.size(), (size_t) textBytes), std::memory_order_relaxed);
        }
        // Even again; when another writer stepped past this one in the meantime, its sequence stands
        auto expected = mine;
        const bool released = at (s.sequence).compare_exchange_strong (expected, mine + 1, std::memory_order_release,
                                                                     std::memory_order_relaxed);
        return owned && released ? Write::done : Write::lost;
    }

    // A free slot, or one whose writer stopped stamping it: the slot's index, or -1 when the board is full. The slot is
    // emptied before it is stamped, so no reader sees the last owner's text under this one.
    int claim (Layout& b, std::uint64_t token, std::int64_t now)
    {
        for (int pass = 0; pass < 2; ++pass)   // free slots first, then stale ones
            for (int i = 0; i < numSlots; ++i)
            {
                auto& s = b.slot[i];
                auto owner = at (s.owner).load (std::memory_order_acquire);
                if (pass == 0 ? owner != 0 : (owner == 0 || ! isStale (at (s.stamp).load (std::memory_order_acquire), now)))
                    continue;
                if (at (s.owner).compare_exchange_strong (owner, token, std::memory_order_acq_rel))
                {
                    if (writeText (s, {}, token, true) == Write::lost)
                        continue;   // taken from under it again
                    at (s.stamp).store (now, std::memory_order_release);
                    return i;
                }
            }
        return -1;
    }
}

//==============================================================================
std::string format (const Fields& fields)
{
    std::string text;
    for (const auto& [key, value] : fields)
    {
        std::string k = key, v = value;
        k.erase (std::remove_if (k.begin(), k.end(), [] (char c) { return c == '=' || c == '\n' || c == '\r'; }), k.end());
        v.erase (std::remove_if (v.begin(), v.end(), [] (char c) { return c == '\n' || c == '\r'; }), v.end());
        if (! k.empty())
            text.append (k).append (1, '=').append (v).append (1, '\n');
    }
    return text;
}

Fields parse (const std::string& text)
{
    Fields fields;
    size_t start = 0;
    while (start < text.size())
    {
        auto end = text.find ('\n', start);
        if (end == std::string::npos)
            end = text.size();
        const auto line = text.substr (start, end - start);
        if (const auto eq = line.find ('='); eq != std::string::npos && eq > 0)
            fields[line.substr (0, eq)] = line.substr (eq + 1);
        start = end + 1;
    }
    return fields;
}

std::uint32_t processId()
{
   #if defined (_WIN32)
    return (std::uint32_t) GetCurrentProcessId();
   #else
    return (std::uint32_t) getpid();
   #endif
}

std::int64_t nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds> (system_clock::now().time_since_epoch()).count();
}

bool available()
{
    return board() != nullptr;
}

std::string posixTestBoardName (const std::string& name)
{
    std::uint64_t hash = 14695981039346656037ull;
    for (const unsigned char byte : name)
        hash = (hash ^ byte) * 1099511628211ull;

    std::string path = "/WujiTest.0000000000000000";
    constexpr char digits[] = "0123456789abcdef";
    for (std::size_t digit = 0; digit < 16; ++digit)
    {
        path[path.size() - 1 - digit] = digits[hash & 0xf];
        hash >>= 4;
    }
    return path;
}

bool useTestBoard (const std::string& name)
{
    if (boardOpened().load())
        return false;
   #if defined (_WIN32)
    std::string mapping = std::string (boardName) + ".test.";
    for (const char c : name)
        mapping += std::isalnum ((unsigned char) c) != 0 || c == '-' || c == '_' ? c : '_';
    testMappingName() = std::move (mapping);
   #else
    testMappingName() = posixTestBoardName (name);
   #endif
    return true;
}

//==============================================================================
bool Writer::publish (const std::string& text)
{
    auto* b = board();
    if (b == nullptr || text.size() + checkLineBytes > (size_t) textBytes)
        return false;
    if (token == 0)
        token = newToken();
    const auto now = nowMs();
    if (index >= 0 && at (b->slot[index].owner).load (std::memory_order_acquire) != token)
        index = -1;   // stopped stamping long enough for another writer to take it: find another
    if (index < 0)
    {
        index = claim (*b, token, now);
        if (index < 0)
            return false;
        written = false;
    }
    auto& s = b->slot[index];
    const auto full = withCheck (text);
    std::string shown;
    if (! written || full != last || (copyText (s, token, shown) && shown != full))
    {
        const auto result = writeText (s, full, token, false);
        if (result == Write::lost)
        {
            index = -1;
            written = false;
            return false;
        }
        written = result == Write::done;
        if (written)
            last = full;
    }
    at (s.stamp).store (now, std::memory_order_release);
    return true;
}

void Writer::withdraw()
{
    if (index < 0)
        return;
    if (auto* b = board())
    {
        auto& s = b->slot[index];
        if (at (s.owner).load (std::memory_order_acquire) == token)
        {
            at (s.stamp).store (0, std::memory_order_release);   // stale before free: the next owner's readers wait for its stamp
            auto expected = token;
            at (s.owner).compare_exchange_strong (expected, 0, std::memory_order_acq_rel);
        }
    }
    index = -1;
    written = false;
}

std::vector<Entry> read()
{
    std::vector<Entry> entries;
    auto* b = board();
    if (b == nullptr)
        return entries;
    const auto now = nowMs();
    for (int i = 0; i < numSlots; ++i)
    {
        auto& s = b->slot[i];
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            const auto owner = at (s.owner).load (std::memory_order_acquire);
            if (owner == 0 || isStale (at (s.stamp).load (std::memory_order_acquire), now))
                break;
            std::string text;
            if (! copyText (s, owner, text) || ! verify (text))
                continue;
            if (! text.empty())   // empty: taken, nothing written yet
                entries.push_back ({ i, owner, std::move (text) });
            break;
        }
    }
    return entries;
}
}
