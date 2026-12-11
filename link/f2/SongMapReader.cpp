#include "SongMapReader.h"

#include "LinkBoard.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace WUJA_SONGMAP_NAMESPACE::link
{
namespace
{
    namespace board = wujiaudio::linkboard;

    std::string field (const board::Fields& f, const char* key)
    {
        const auto it = f.find (key);
        return it == f.end() ? std::string() : it->second;
    }

    bool version1 (const std::string& v) { return v == "1" || v.rfind ("1.", 0) == 0; }

    // FELONY's SongMap: a type's name without spaces, dashes or underscores, lower case
    std::string squash (const std::string& s)
    {
        std::string out;
        for (const char c : s)
            if (c != ' ' && c != '_' && c != '-')
                out += (char) std::tolower ((unsigned char) c);
        return out;
    }

    bool isDrop (const std::string& type)
    {
        const auto s = squash (type);
        return s == "drop" || s == "drop2" || s == "drop3";
    }

    bool digits (const std::string& s)
    {
        return ! s.empty() && s.size() <= 5 && std::all_of (s.begin(), s.end(), [] (char c) { return c >= '0' && c <= '9'; });
    }

    constexpr int maxBar = 9999;   // FELONY's
    const char* const dot = " \xc2\xb7 ";
}

std::vector<int> songMapDrops (const std::string& text)
{
    std::vector<int> out;
    std::istringstream words (text);
    std::string word;
    while (words >> word)
    {
        std::string bar, type;
        if (const auto colon = word.find (':'); colon != std::string::npos)
        {
            bar = word.substr (0, colon);
            type = word.substr (colon + 1);
        }
        else if (const auto eq = word.find ('='); eq != std::string::npos)
        {
            type = word.substr (0, eq);
            bar = word.substr (eq + 1);
        }
        if (! isDrop (type) || ! digits (bar))
            continue;
        const int b = std::atoi (bar.c_str());
        if (b >= 1 && b <= maxBar)
            out.push_back (b);
    }
    std::sort (out.begin(), out.end());
    out.erase (std::unique (out.begin(), out.end()), out.end());
    return out;
}

std::string SongMapSource::label() const
{
    return name.empty() ? kind : kind + dot + name;
}

std::vector<SongMapSource> collectSongMaps (const std::vector<board::Entry>& entries, std::uint32_t thisProcess, const std::string& thisHost)
{
    std::vector<SongMapSource> out;
    for (const auto& e : entries)
    {
        const auto f = board::parse (e.text);
        const auto kind = field (f, "kind");
        if (f.find ("map") == f.end())
            continue;
        if (kind == "FELONY")
        {
            if (! version1 (field (f, "link")) || field (f, "map.on") != "1")
                continue;   // a FELONY too old for the link, or its map off
        }
        else if (kind == "LOCKDOWN")
        {
            const auto share = field (f, "share");
            if (! version1 (field (f, "board")) || (share != "send" && share != "both"))
                continue;
        }
        else
            continue;
        SongMapSource s;
        s.kind = kind;
        s.name = field (f, "name");
        s.host = field (f, "host");
        s.map = field (f, "map");
        s.pid = (std::uint32_t) std::strtoul (field (f, "pid").c_str(), nullptr, 10);
        s.sameProcess = s.pid != 0 && s.pid == thisProcess;
        s.sameHost = s.sameProcess || (! thisHost.empty() && s.host == thisHost);
        out.push_back (std::move (s));
    }
    // The nearest first: this process, this host, any; FELONY before LOCKDOWN; the board's order kept
    std::stable_sort (out.begin(), out.end(), [] (const SongMapSource& a, const SongMapSource& b)
    {
        const auto rank = [] (const SongMapSource& s) { return (s.sameProcess ? 0 : s.sameHost ? 2 : 4) + (s.kind == "FELONY" ? 0 : 1); };
        return rank (a) < rank (b);
    });
    return out;
}

void SongMapReader::update (bool wanted)
{
    if (! wanted)
        return;
    update (board::available() ? board::read() : std::vector<board::Entry> {});
}

void SongMapReader::update (const std::vector<board::Entry>& entries)
{
    const auto found = collectSongMaps (entries, board::processId(), host);
    std::string label;
    std::vector<int> drops;
    for (const auto& s : found)
    {
        drops = songMapDrops (s.map);
        if (! drops.empty())
        {
            label = s.label();
            break;
        }
    }
    if (drops.size() > (size_t) maxDrops)
        drops.resize ((size_t) maxDrops);
    {
        const std::lock_guard<std::mutex> g (lock);
        followedLabel = label;
        if (label.empty())
            return;   // no map with a drop shows: what was given last stays
        if (drops == given)
            return;
        given = drops;
    }
    handOver (drops);
}

std::string SongMapReader::following() const
{
    const std::lock_guard<std::mutex> g (lock);
    return followedLabel;
}

std::vector<int> SongMapReader::drops() const
{
    const std::lock_guard<std::mutex> g (lock);
    return given;
}

std::string SongMapReader::store() const
{
    const std::lock_guard<std::mutex> g (lock);
    std::string out;
    for (const int b : given)
        out += (out.empty() ? "" : " ") + std::to_string (b);
    return out;
}

void SongMapReader::restore (const std::string& text)
{
    std::vector<int> drops;
    std::istringstream words (text);
    std::string word;
    while (words >> word)
        if (digits (word))
            if (const int b = std::atoi (word.c_str()); b >= 1 && b <= maxBar)
                drops.push_back (b);
    std::sort (drops.begin(), drops.end());
    drops.erase (std::unique (drops.begin(), drops.end()), drops.end());
    if (drops.size() > (size_t) maxDrops)
        drops.resize ((size_t) maxDrops);
    {
        const std::lock_guard<std::mutex> g (lock);
        given = drops;
        followedLabel.clear();
    }
    handOver (drops);
}

// The audio thread's copy, a seqlock: odd while it is written (one writer: under `lock`'s callers, the message thread)
void SongMapReader::handOver (const std::vector<int>& drops)
{
    const std::lock_guard<std::mutex> g (lock);
    sequence.fetch_add (1, std::memory_order_acq_rel);
    const int n = std::min ((int) drops.size(), maxDrops);
    for (int i = 0; i < n; ++i)
        bars[(size_t) i].store (drops[(size_t) i], std::memory_order_relaxed);
    count.store (n, std::memory_order_relaxed);
    sequence.fetch_add (1, std::memory_order_release);
}

int SongMapReader::read (std::array<int, maxDrops>& out) const noexcept
{
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        const auto before = sequence.load (std::memory_order_acquire);
        if ((before & 1u) != 0)
            continue;
        const int n = std::clamp (count.load (std::memory_order_relaxed), 0, maxDrops);
        for (int i = 0; i < n; ++i)
            out[(size_t) i] = bars[(size_t) i].load (std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_acquire);
        if (sequence.load (std::memory_order_relaxed) == before)
            return n;
    }
    return -1;
}
}
