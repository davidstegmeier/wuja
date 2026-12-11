#include "link/VocalMap.h"

#include "link/LinkBoard.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>

#if defined (_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <cerrno>
 #include <fcntl.h>
 #include <sys/mman.h>
 #include <sys/stat.h>
 #include <unistd.h>
#endif

namespace xiao::vocalmap
{
namespace board = wujiaudio::linkboard;

namespace detail
{
    constexpr int frameWords = (int) (sizeof (VocalFrame) / 8);
    static_assert (sizeof (VocalFrame) % 8 == 0 && alignof (VocalFrame) <= 8);
    static_assert (sizeof (void*) == 8, "a reader's 64-bit atomic loads must be plain loads (its view is read-only)");

    // The shared memory, as every process lays it out: plain integers, reached only through std::atomic_ref. A new mapping
    // is zeroed by the system, which reads as an empty map (pass 0: never written; liveCount 0).
    struct Header
    {
        std::uint32_t magic, layout, headerBytes, slotBytes, liveSlotBytes, slots, liveSlots, hop;
        std::uint64_t rateBits;          // the sample rate: a double's bits
        std::uint32_t pid, instance;
        std::uint32_t generation, pass;  // generation: counted up whenever the map is emptied; pass: the tap's
        std::int64_t heartbeatUs;
        std::int64_t newestSong;
        std::uint64_t liveCount;
        std::uint64_t reserved[22];
    };

    struct Slot
    {
        std::uint64_t sequence;          // odd while the frame is being written
        std::uint64_t words[frameWords];
    };

    struct LiveSlot
    {
        std::uint64_t sequence;
        std::uint64_t counter;
        std::int64_t clockUs;
        std::uint64_t words[frameWords];
    };

    struct Layout
    {
        Header header;
        Slot song[capacity];
        LiveSlot live[liveCapacity];
    };

    static_assert (sizeof (Header) == 256 && sizeof (Slot) == 80 && sizeof (LiveSlot) == 96);
    static_assert (offsetof (Layout, song) % 8 == 0 && offsetof (Layout, live) % 8 == 0);
    static_assert (std::atomic_ref<std::uint64_t>::is_always_lock_free && std::atomic_ref<std::int64_t>::is_always_lock_free
                   && std::atomic_ref<std::uint32_t>::is_always_lock_free,
                   "the map's atomics must be lock-free to be shared between processes");

    constexpr std::size_t mapBytes = sizeof (Layout);

    template <typename T>
    std::atomic_ref<T> at (const T& value) noexcept
    {
        return std::atomic_ref<T> (const_cast<T&> (value));   // loads only, for a read-only view
    }

    // The shared memory itself: made (the writer's) or opened read-only (a reader's)
    class Mapping
    {
    public:
        // A new mapping of that name, zeroed by the system; null when it can't be had, with `taken` set when the name is
        // already there (another writer's, a reader's hold on a gone writer's, or on POSIX one left by a process of the
        // same pid that died): never taken over, so two writers never share a block
        static std::unique_ptr<Mapping> create (const std::string& name, bool& taken)
        {
            std::unique_ptr<Mapping> m (new Mapping());
            taken = false;
           #if defined (_WIN32)
            const auto wide = L"Local\\" + std::wstring (name.begin(), name.end());   // the name is ASCII
            m->handle = CreateFileMappingW (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, (DWORD) ((std::uint64_t) mapBytes >> 32),
                                            (DWORD) (mapBytes & 0xffffffffu), wide.c_str());
            if (m->handle == nullptr)
                return nullptr;
            if (GetLastError() == ERROR_ALREADY_EXISTS)
            {
                taken = true;
                return nullptr;   // the destructor closes the handle to it
            }
            m->view = MapViewOfFile (m->handle, FILE_MAP_ALL_ACCESS, 0, 0, mapBytes);
           #else
            m->path = "/" + name;
            const int fd = shm_open (m->path.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
            if (fd < 0)
            {
                taken = errno == EEXIST;
                return nullptr;
            }
            m->unlinkOnClose = true;
            if (ftruncate (fd, (off_t) mapBytes) != 0)
            {
                close (fd);
                return nullptr;
            }
            void* mapped = mmap (nullptr, mapBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            close (fd);
            m->view = mapped == MAP_FAILED ? nullptr : mapped;
           #endif
            if (m->view == nullptr)
                return nullptr;
            return m;
        }

        static std::unique_ptr<Mapping> openRead (const std::string& name)
        {
            std::unique_ptr<Mapping> m (new Mapping());
           #if defined (_WIN32)
            const auto wide = L"Local\\" + std::wstring (name.begin(), name.end());
            m->handle = OpenFileMappingW (FILE_MAP_READ, FALSE, wide.c_str());
            if (m->handle == nullptr)
                return nullptr;
            m->view = MapViewOfFile (m->handle, FILE_MAP_READ, 0, 0, mapBytes);   // fails for a smaller mapping
           #else
            const auto path = "/" + name;
            const int fd = shm_open (path.c_str(), O_RDONLY, 0);
            if (fd < 0)
                return nullptr;
            struct stat info {};
            if (fstat (fd, &info) != 0 || info.st_size < (off_t) mapBytes)
            {
                close (fd);
                return nullptr;
            }
            void* mapped = mmap (nullptr, mapBytes, PROT_READ, MAP_SHARED, fd, 0);
            close (fd);
            m->view = mapped == MAP_FAILED ? nullptr : mapped;
           #endif
            if (m->view == nullptr)
                return nullptr;
            return m;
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
                munmap (view, mapBytes);
            if (unlinkOnClose)
                shm_unlink (path.c_str());
           #endif
        }

        void* data() const noexcept { return view; }

        Mapping (const Mapping&) = delete;
        Mapping& operator= (const Mapping&) = delete;

    private:
        Mapping() = default;
        void* view = nullptr;
       #if defined (_WIN32)
        HANDLE handle = nullptr;
       #else
        std::string path;
        bool unlinkOnClose = false;
       #endif
    };

    std::int64_t floorDiv (std::int64_t a, std::int64_t b) noexcept
    {
        const auto q = a / b;
        return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
    }

    std::size_t slotOf (std::int64_t hopIndex) noexcept
    {
        return (std::size_t) (hopIndex & (std::int64_t) (capacity - 1));   // capacity is a power of two: mod, also below 0
    }

    // A seqlock's write (one writer): odd, the words, even
    void writeWords (std::uint64_t& sequence, std::uint64_t* to, const std::uint64_t* from, int count) noexcept
    {
        const auto s = at (sequence).load (std::memory_order_relaxed);
        at (sequence).store (s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_release);
        for (int w = 0; w < count; ++w)
            at (to[w]).store (from[w], std::memory_order_relaxed);
        at (sequence).store (s + 2, std::memory_order_release);
    }

    State readState (const Layout& l) noexcept
    {
        State s;
        const auto& h = l.header;
        if (at (h.magic).load (std::memory_order_acquire) != mapMagic || at (h.layout).load (std::memory_order_relaxed) != (std::uint32_t) layoutVersion
            || at (h.headerBytes).load (std::memory_order_relaxed) != sizeof (Header) || at (h.slotBytes).load (std::memory_order_relaxed) != sizeof (Slot)
            || at (h.liveSlotBytes).load (std::memory_order_relaxed) != sizeof (LiveSlot)
            || at (h.slots).load (std::memory_order_relaxed) != (std::uint32_t) capacity
            || at (h.liveSlots).load (std::memory_order_relaxed) != (std::uint32_t) liveCapacity)
            return s;
        s.sampleRate = std::bit_cast<double> (at (h.rateBits).load (std::memory_order_relaxed));
        s.hop = (int) at (h.hop).load (std::memory_order_relaxed);
        s.pid = at (h.pid).load (std::memory_order_relaxed);
        s.instance = at (h.instance).load (std::memory_order_relaxed);
        s.generation = at (h.generation).load (std::memory_order_relaxed);
        s.pass = at (h.pass).load (std::memory_order_acquire);
        s.heartbeatUs = at (h.heartbeatUs).load (std::memory_order_relaxed);
        s.newestSong = at (h.newestSong).load (std::memory_order_relaxed);
        s.liveCount = at (h.liveCount).load (std::memory_order_acquire);
        s.valid = s.hop > 0 && s.hop == hopFor (s.sampleRate);
        return s;
    }
}

using namespace detail;

//==============================================================================
std::int64_t clockUs() noexcept
{
    using namespace std::chrono;
    return duration_cast<microseconds> (steady_clock::now().time_since_epoch()).count();
}

std::uint32_t newInstance() noexcept
{
    static std::atomic<std::uint32_t> counter { 0 };
    return ++counter;
}

std::string mapName (std::uint32_t pid, std::uint32_t instance)
{
   #if defined (__APPLE__)
    const std::string base = "WAXVM";   // macOS's shared memory names stop at 31 bytes
   #else
    const std::string base = "WujiAudio.XiaoVocalMap.";
   #endif
    return base + std::to_string (layoutVersion) + "." + std::to_string (pid) + "." + std::to_string (instance);
}

//==============================================================================
Writer::Writer() = default;

Writer::~Writer()
{
    close();
}

bool Writer::open (std::uint32_t instance, double sampleRate)
{
    if (! (sampleRate > 0.0))
        sampleRate = 48000.0;
    if (layout != nullptr && instance == instanceId)
    {
        if (sampleRate != rate)
            lay (sampleRate, true);   // another rate: every frame's position and slot mean something else now
        return true;
    }
    close();
    // The first free name: "<name>", then "<name>.2" ... (a name already there is someone else's)
    const auto base = mapName (board::processId(), instance);
    std::string name;
    std::unique_ptr<Mapping> made;
    for (int k = 1; k <= maxNames && made == nullptr; ++k)
    {
        name = k == 1 ? base : base + "." + std::to_string (k);
        bool taken = false;
        made = Mapping::create (name, taken);
        if (made == nullptr && ! taken)
            return false;   // no shared memory here at all
    }
    if (made == nullptr)
        return false;
    mapping = std::move (made);
    layout = static_cast<Layout*> (mapping->data());
    instanceId = instance;
    shownName = name;
    // A new map, zeroed by the system: its generation, passes and live frames start again
    generation = 0;
    pass = 0;
    liveCount = 0;
    lay (sampleRate, false);
    return true;
}

void Writer::lay (double sampleRate, bool empty) noexcept
{
    auto& h = layout->header;
    at (h.magic).store (0, std::memory_order_release);   // not a map while it is laid out
    rate = sampleRate;
    hopSize = hopFor (sampleRate);
    if (empty)
    {
        ++generation;
        const VocalFrame none {};
        std::uint64_t words[frameWords];
        std::memcpy (words, &none, sizeof (none));
        for (auto& s : layout->song)
            writeWords (s.sequence, s.words, words, frameWords);
        for (auto& s : layout->live)
        {
            const auto q = at (s.sequence).load (std::memory_order_relaxed);
            at (s.sequence).store (q + 1, std::memory_order_relaxed);
            std::atomic_thread_fence (std::memory_order_release);
            at (s.counter).store (std::numeric_limits<std::uint64_t>::max(), std::memory_order_relaxed);
            at (s.sequence).store (q + 2, std::memory_order_release);
        }
    }
    else if (generation == 0)
        generation = 1;
    at (h.layout).store ((std::uint32_t) layoutVersion, std::memory_order_relaxed);
    at (h.headerBytes).store ((std::uint32_t) sizeof (Header), std::memory_order_relaxed);
    at (h.slotBytes).store ((std::uint32_t) sizeof (Slot), std::memory_order_relaxed);
    at (h.liveSlotBytes).store ((std::uint32_t) sizeof (LiveSlot), std::memory_order_relaxed);
    at (h.slots).store ((std::uint32_t) capacity, std::memory_order_relaxed);
    at (h.liveSlots).store ((std::uint32_t) liveCapacity, std::memory_order_relaxed);
    at (h.hop).store ((std::uint32_t) hopSize, std::memory_order_relaxed);
    at (h.rateBits).store (std::bit_cast<std::uint64_t> (rate), std::memory_order_relaxed);
    at (h.pid).store (board::processId(), std::memory_order_relaxed);
    at (h.instance).store (instanceId, std::memory_order_relaxed);
    at (h.generation).store (generation, std::memory_order_relaxed);
    at (h.pass).store (pass, std::memory_order_relaxed);
    at (h.newestSong).store (-1, std::memory_order_relaxed);
    at (h.liveCount).store (liveCount, std::memory_order_relaxed);
    at (h.magic).store (mapMagic, std::memory_order_release);
}

void Writer::close()
{
    layout = nullptr;
    mapping.reset();
    shownName.clear();
    instanceId = 0;
    rate = 0.0;
    hopSize = 0;
}

void Writer::heartbeat (std::int64_t nowUs) noexcept
{
    now = nowUs;
    if (layout != nullptr)
        at (layout->header.heartbeatUs).store (nowUs, std::memory_order_relaxed);
}

void Writer::write (const VocalFrame& f) noexcept
{
    if (layout == nullptr)
        return;
    auto& h = layout->header;
    std::uint64_t words[frameWords];
    std::memcpy (words, &f, sizeof (f));
    if (f.songSample != -1)
    {
        if (f.pass > pass)
        {
            pass = f.pass;   // the header's pass first: a reader never sees a frame newer than the pass it is told
            at (h.pass).store (pass, std::memory_order_release);
        }
        auto& s = layout->song[slotOf (floorDiv (f.songSample, hopSize))];
        writeWords (s.sequence, s.words, words, frameWords);
        at (h.newestSong).store (f.songSample, std::memory_order_release);
    }
    auto& l = layout->live[liveCount % (std::uint64_t) liveCapacity];
    const auto q = at (l.sequence).load (std::memory_order_relaxed);
    at (l.sequence).store (q + 1, std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_release);
    at (l.counter).store (liveCount, std::memory_order_relaxed);
    at (l.clockUs).store (now, std::memory_order_relaxed);
    for (int w = 0; w < frameWords; ++w)
        at (l.words[w]).store (words[w], std::memory_order_relaxed);
    at (l.sequence).store (q + 2, std::memory_order_release);
    at (h.liveCount).store (++liveCount, std::memory_order_release);
}

State Writer::state() const noexcept
{
    return layout != nullptr ? readState (*layout) : State {};
}

//==============================================================================
std::unique_ptr<View> View::open (const std::string& name)
{
    auto mapping = Mapping::openRead (name);
    if (mapping == nullptr)
        return nullptr;
    std::unique_ptr<View> v (new View());
    v->layout = static_cast<const Layout*> (mapping->data());
    v->mapping = std::move (mapping);
    return v;
}

View::~View() = default;

State View::state() const noexcept
{
    return readState (*layout);
}

Found View::lookup (std::int64_t songSample, const State& s, VocalFrame& out) const noexcept
{
    if (! s.valid)
        return Found::none;
    const auto k = floorDiv (songSample, s.hop);
    const auto& slot = layout->song[slotOf (k)];
    std::uint64_t words[frameWords];
    for (int attempt = 0; attempt <= retries; ++attempt)
    {
        const auto before = at (slot.sequence).load (std::memory_order_acquire);
        if ((before & 1u) != 0)
            continue;   // being written
        for (int w = 0; w < frameWords; ++w)
            words[w] = at (slot.words[w]).load (std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_acquire);
        if (at (slot.sequence).load (std::memory_order_relaxed) != before)
            continue;   // torn
        VocalFrame f;
        std::memcpy (&f, words, sizeof (f));
        if (f.pass == 0 || f.songSample != k * s.hop)
            return Found::none;   // never written, or another song position (a wrap)
        out = f;
        return f.pass >= s.pass ? Found::current : Found::older;
    }
    return Found::none;
}

bool View::live (std::uint64_t counter, LiveFrame& out) const noexcept
{
    const auto count = at (layout->header.liveCount).load (std::memory_order_acquire);
    if (counter >= count || count - counter > (std::uint64_t) liveCapacity)
        return false;
    const auto& slot = layout->live[counter % (std::uint64_t) liveCapacity];
    std::uint64_t words[frameWords];
    for (int attempt = 0; attempt <= retries; ++attempt)
    {
        const auto before = at (slot.sequence).load (std::memory_order_acquire);
        if ((before & 1u) != 0)
            continue;
        const auto c = at (slot.counter).load (std::memory_order_relaxed);
        const auto clock = at (slot.clockUs).load (std::memory_order_relaxed);
        for (int w = 0; w < frameWords; ++w)
            words[w] = at (slot.words[w]).load (std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_acquire);
        if (at (slot.sequence).load (std::memory_order_relaxed) != before)
            continue;
        if (c != counter)
            return false;   // overwritten since
        std::memcpy (&out.frame, words, sizeof (out.frame));
        out.counter = c;
        out.clockUs = clock;
        return true;
    }
    return false;
}

bool View::newestLive (LiveFrame& out) const noexcept
{
    const auto count = at (layout->header.liveCount).load (std::memory_order_acquire);
    return count > 0 && live (count - 1, out);
}
} // namespace xiao::vocalmap

