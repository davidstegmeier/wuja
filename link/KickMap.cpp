#include "KickMap.h"

#include "LinkBoard.h"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>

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

namespace wujiaudio::kickmap
{
namespace detail
{
    // The shared memory as every process lays it out: 64-bit words, reached only through std::atomic_ref. A new mapping
    // is zeroed by the system: no header (not valid yet), every cell empty.
    //
    // Header (headerWords): 0 magic | layout << 32, 1 cellsPerBeat | capacity << 32, 2 pid | instance << 32,
    // 3 heartbeat (clockUs), 4 tempo (a double's bits), 5 ppq (a double's bits), 6 playing.
    // A cell (cellWords): 0 sequence (odd while it is written), 1 its cell index + 1 (0: never written), 2 pass | count
    // << 32, then per hit 3 words: ppq (a double's bits), velocity | punch << 32 (floats' bits), kick (a float's bits).
    constexpr int headerWords = 32;
    constexpr int hitWords = 3;
    constexpr int cellWords = 3 + hitsPerCell * hitWords;
    constexpr std::size_t totalWords = (std::size_t) headerWords + (std::size_t) capacity * cellWords;
    constexpr std::size_t mapBytes = totalWords * sizeof (std::uint64_t);

    static_assert (std::atomic_ref<std::uint64_t>::is_always_lock_free,
                   "the map's atomics must be lock-free to be shared between processes");
    static_assert (sizeof (void*) == 8, "a reader's 64-bit atomic loads must be plain loads (its view is read-only)");

    std::atomic_ref<std::uint64_t> at (const std::uint64_t& word) noexcept
    {
        return std::atomic_ref<std::uint64_t> (const_cast<std::uint64_t&> (word));   // loads only, for a read-only view
    }

    class Mapping
    {
    public:
        // A new mapping of that name, zeroed by the system; null when it can't be had, with `taken` set when the name is
        // already there (another writer's, a reader's hold on a gone writer's, or on POSIX one left by a process of the
        // same pid that died): never taken over, so two writers never share a block
        static std::unique_ptr<Mapping> create (const std::string& name, bool& taken)
        {
            taken = false;
            std::unique_ptr<Mapping> m (new Mapping());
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
}

namespace
{
    using detail::at;

    std::uint64_t bitsOf (double d) noexcept { return std::bit_cast<std::uint64_t> (d); }
    double doubleOf (std::uint64_t w) noexcept { return std::bit_cast<double> (w); }
    std::uint64_t bitsOf (float lo, float hi) noexcept
    {
        return (std::uint64_t) std::bit_cast<std::uint32_t> (lo) | ((std::uint64_t) std::bit_cast<std::uint32_t> (hi) << 32);
    }
    float lowFloat (std::uint64_t w) noexcept { return std::bit_cast<float> ((std::uint32_t) (w & 0xffffffffu)); }
    float highFloat (std::uint64_t w) noexcept { return std::bit_cast<float> ((std::uint32_t) (w >> 32)); }

    std::int64_t cellOf (double ppq) noexcept { return (std::int64_t) std::floor (ppq * cellsPerBeat); }

    std::uint64_t* cellAt (std::uint64_t* words, std::int64_t cell) noexcept
    {
        const auto slot = (std::size_t) (cell & (std::int64_t) (capacity - 1));
        return words + detail::headerWords + slot * (std::size_t) detail::cellWords;
    }
    const std::uint64_t* cellAt (const std::uint64_t* words, std::int64_t cell) noexcept
    {
        return cellAt (const_cast<std::uint64_t*> (words), cell);
    }

    // A cell's words copied under its seqlock; false when it tore every time
    bool readCell (const std::uint64_t* c, std::uint64_t (&out)[detail::cellWords]) noexcept
    {
        for (int attempt = 0; attempt <= retries; ++attempt)
        {
            const auto before = at (c[0]).load (std::memory_order_acquire);
            if ((before & 1u) != 0)
                continue;
            out[0] = before;
            for (int w = 1; w < detail::cellWords; ++w)
                out[w] = at (c[w]).load (std::memory_order_relaxed);
            std::atomic_thread_fence (std::memory_order_acquire);
            if (at (c[0]).load (std::memory_order_relaxed) == before)
                return true;
        }
        return false;
    }

    // The writer's own cell writes, under the seqlock (one writer: no compare-and-swap needed)
    void writeCell (std::uint64_t* c, const std::uint64_t (&in)[detail::cellWords]) noexcept
    {
        const auto sequence = at (c[0]).load (std::memory_order_relaxed);
        at (c[0]).store (sequence + 1, std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_release);
        for (int w = 1; w < detail::cellWords; ++w)
            at (c[w]).store (in[w], std::memory_order_relaxed);
        at (c[0]).store (sequence + 2, std::memory_order_release);
    }
}

std::int64_t clockUs() noexcept
{
    return std::chrono::duration_cast<std::chrono::microseconds> (std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::uint32_t newInstance() noexcept
{
    static std::atomic<std::uint32_t> next { 1 };
    return next.fetch_add (1);
}

std::string mapName (std::uint32_t pid, std::uint32_t instance)
{
   #if defined (__APPLE__)
    const std::string base = "WAKM";   // macOS's shared memory names stop at 31 bytes
   #else
    const std::string base = "WujiAudio.KickMap.";
   #endif
    return base + std::to_string (layoutVersion) + "." + std::to_string (pid) + "." + std::to_string (instance);
}

//==============================================================================
Writer::Writer() = default;

Writer::~Writer()
{
    close();
}

bool Writer::open (std::uint32_t instance)
{
    close();
    // The first free name: "<name>", then "<name>.2" ... (a name already there is someone else's)
    const auto base = mapName (linkboard::processId(), instance);
    std::string name;
    std::unique_ptr<detail::Mapping> m;
    for (int k = 1; k <= maxNames && m == nullptr; ++k)
    {
        name = k == 1 ? base : base + "." + std::to_string (k);
        bool taken = false;
        m = detail::Mapping::create (name, taken);
        if (m == nullptr && ! taken)
            return false;   // no shared memory here at all
    }
    if (m == nullptr)
        return false;
    // A new mapping: every cell never written, no header yet (the system zeroes it)
    auto* w = static_cast<std::uint64_t*> (m->data());
    at (w[1]).store ((std::uint64_t) cellsPerBeat | ((std::uint64_t) capacity << 32), std::memory_order_relaxed);
    at (w[2]).store ((std::uint64_t) linkboard::processId() | ((std::uint64_t) instance << 32), std::memory_order_relaxed);
    at (w[3]).store ((std::uint64_t) clockUs(), std::memory_order_relaxed);
    at (w[0]).store ((std::uint64_t) mapMagic | ((std::uint64_t) layoutVersion << 32), std::memory_order_release);
    mapping = std::move (m);
    words = w;
    shownName = name;
    pass = 1;
    return true;
}

void Writer::close()
{
    if (words != nullptr)
        at (words[6]).store (0, std::memory_order_relaxed);
    words = nullptr;
    mapping.reset();
    shownName.clear();
}

void Writer::block (double ppqStart, double ppqEnd, double bpm, bool playing, bool jumped) noexcept
{
    if (words == nullptr)
        return;
    at (words[3]).store ((std::uint64_t) clockUs(), std::memory_order_relaxed);
    at (words[4]).store (bitsOf (bpm), std::memory_order_relaxed);
    at (words[5]).store (bitsOf (ppqStart), std::memory_order_relaxed);
    at (words[6]).store (playing ? 1u : 0u, std::memory_order_release);
    if (! playing)
    {
        playingNow = false;
        return;
    }
    if (jumped || ! playingNow)
        pass = pass + 1 == 0 ? 1 : pass + 1;
    playingNow = true;

    // Each cell this block plays, emptied the first time this pass reaches it
    const auto first = std::max<std::int64_t> (0, cellOf (ppqStart));
    const auto last = cellOf (std::nextafter (ppqEnd, ppqStart));
    for (auto cell = first; cell <= last && cell - first < capacity; ++cell)
    {
        auto* c = cellAt (words, cell);
        const auto index = at (c[1]).load (std::memory_order_relaxed);
        const auto passed = (std::uint32_t) (at (c[2]).load (std::memory_order_relaxed) & 0xffffffffu);
        if (index != (std::uint64_t) cell + 1 || passed != pass)
        {
            std::uint64_t fresh[detail::cellWords] {};
            fresh[1] = (std::uint64_t) cell + 1;
            fresh[2] = pass;
            writeCell (c, fresh);
        }
    }
}

void Writer::hit (const Hit& h) noexcept
{
    if (words == nullptr || ! playingNow || ! (h.ppq >= 0.0))
        return;
    const auto cell = cellOf (h.ppq);
    auto* c = cellAt (words, cell);
    std::uint64_t now[detail::cellWords];
    for (int w = 0; w < detail::cellWords; ++w)
        now[w] = at (c[w]).load (std::memory_order_relaxed);
    if (now[1] != (std::uint64_t) cell + 1 || (std::uint32_t) (now[2] & 0xffffffffu) != pass)
    {
        std::fill (std::begin (now), std::end (now), 0);
        now[1] = (std::uint64_t) cell + 1;
        now[2] = pass;
    }
    const auto count = (int) (now[2] >> 32);
    if (count >= hitsPerCell)
        return;
    auto* hw = now + 3 + count * detail::hitWords;
    hw[0] = bitsOf (h.ppq);
    hw[1] = bitsOf (h.velocity, h.punchSeconds);
    hw[2] = bitsOf (h.kickSeconds, 0.0f);
    now[2] = pass | ((std::uint64_t) (count + 1) << 32);
    writeCell (c, now);
}

//==============================================================================
std::unique_ptr<View> View::open (const std::string& name)
{
    auto m = detail::Mapping::openRead (name);
    if (m == nullptr)
        return nullptr;
    std::unique_ptr<View> v (new View());
    v->words = static_cast<const std::uint64_t*> (m->data());
    v->mapping = std::move (m);
    if (! v->state().valid)
        return nullptr;
    return v;
}

View::~View() = default;

State View::state() const noexcept
{
    State s;
    if (words == nullptr)
        return s;
    const auto head = at (words[0]).load (std::memory_order_acquire);
    const auto sizes = at (words[1]).load (std::memory_order_relaxed);
    s.valid = head == ((std::uint64_t) mapMagic | ((std::uint64_t) layoutVersion << 32))
              && sizes == ((std::uint64_t) cellsPerBeat | ((std::uint64_t) capacity << 32));
    if (! s.valid)
        return s;
    const auto who = at (words[2]).load (std::memory_order_relaxed);
    s.pid = (std::uint32_t) (who & 0xffffffffu);
    s.instance = (std::uint32_t) (who >> 32);
    s.playing = at (words[6]).load (std::memory_order_acquire) != 0;
    s.heartbeatUs = (std::int64_t) at (words[3]).load (std::memory_order_relaxed);
    s.bpm = doubleOf (at (words[4]).load (std::memory_order_relaxed));
    s.ppq = doubleOf (at (words[5]).load (std::memory_order_relaxed));
    return s;
}

int View::hits (double from, double to, Hit* out, int max) const noexcept
{
    if (words == nullptr || ! (to > from) || max <= 0)
        return 0;
    int found = 0;
    const auto first = std::max<std::int64_t> (0, cellOf (from));
    const auto last = cellOf (std::nextafter (to, from));
    for (auto cell = first; cell <= last && cell - first < capacity && found < max; ++cell)
    {
        std::uint64_t c[detail::cellWords];
        if (! readCell (cellAt (words, cell), c) || c[1] != (std::uint64_t) cell + 1)
            continue;
        const int count = std::min (hitsPerCell, (int) (c[2] >> 32));
        for (int i = 0; i < count && found < max; ++i)
        {
            const auto* hw = c + 3 + i * detail::hitWords;
            Hit h;
            h.ppq = doubleOf (hw[0]);
            h.velocity = lowFloat (hw[1]);
            h.punchSeconds = highFloat (hw[1]);
            h.kickSeconds = lowFloat (hw[2]);
            if (h.ppq >= from && h.ppq < to)
                out[found++] = h;
        }
    }
    return found;
}
}
