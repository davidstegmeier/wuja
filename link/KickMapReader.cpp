#include "KickMapReader.h"

#include "LinkBoard.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace WUJA_KICKMAP_NAMESPACE::link
{
namespace
{
    namespace board = wujiaudio::linkboard;

    std::string field (const board::Fields& f, const char* key)
    {
        const auto it = f.find (key);
        return it == f.end() ? std::string() : it->second;
    }

    bool knownVersion (const std::string& v)
    {
        return v.empty() || v == "1" || v.rfind ("1.", 0) == 0;
    }

    // The kick sources' kinds: the board's word and the name each plugin shows (MUGSHOT's text keeps LIANGU, its old name, as
    // an ID)
    std::string kindOf (const std::string& boardKind)
    {
        if (boardKind == "LIANGU")
            return "MUGSHOT";
        if (boardKind == "WUJI")
            return "WUJI";
        if (boardKind == "EVICT")   // an EVICT in ROLE KICK, on a kick track of any plugin or audio (stage E)
            return "EVICT";
        return {};
    }

    const char* const dot = " \xc2\xb7 ";
}

std::string KickMapReader::Source::label() const
{
    if (track.empty())
        return kind;
    if (track.rfind (kind, 0) == 0)
        return track;   // "WUJI 3F2A": a track with no name of its own
    return kind + dot + track;
}

std::string KickMapReader::labelOf (const std::string& key)
{
    const auto bar = key.find ('|');
    Source s;
    s.kind = key.substr (0, bar);
    s.track = bar == std::string::npos ? std::string() : key.substr (bar + 1);
    return s.label();
}

KickMapReader::~KickMapReader()
{
    live.store (nullptr);
}

std::vector<KickMapReader::Source> KickMapReader::collect (const std::vector<board::Entry>& entries, std::uint32_t thisProcess,
                                                           const std::string& thisHost)
{
    std::vector<Source> out;
    for (const auto& e : entries)
    {
        const auto f = board::parse (e.text);
        const auto kind = kindOf (field (f, "kind"));
        if (kind.empty() || ! knownVersion (field (f, "board")) || field (f, "kickmap").empty())
            continue;
        Source s;
        s.kind = kind;
        s.map = field (f, "kickmap");
        s.track = field (f, "name");
        s.host = field (f, "host");
        s.pid = (std::uint32_t) std::strtoul (field (f, "pid").c_str(), nullptr, 10);
        s.sameProcess = s.pid == thisProcess;
        s.sameHost = s.sameProcess || (! thisHost.empty() && s.host == thisHost);
        out.push_back (std::move (s));
    }
    return out;
}

void KickMapReader::setChoice (const std::string& key)
{
    if (key == chosen)
        return;
    chosen = key;
    pendingKey.clear();
    missing = patience;   // the one followed now is not waited for: the next update picks again
}

void KickMapReader::setKept (const std::string& key)
{
    pendingKey = key;
    missing = 0;
}

bool KickMapReader::choiceMissing() const
{
    if (chosen.empty())
        return false;
    const std::lock_guard<std::mutex> g (lock);
    return std::none_of (found.begin(), found.end(), [this] (const Source& s) { return s.key() == chosen; });
}

void KickMapReader::update()
{
    update (board::available() ? board::read() : std::vector<board::Entry> {});
}

void KickMapReader::update (const std::vector<board::Entry>& entries)
{
    auto sourcesNow = collect (entries, board::processId(), host);
    const auto allowed = [this] (const Source& s) { return chosen.empty() || s.key() == chosen; };
    const auto store = [&]
    {
        for (auto& s : sourcesNow)
            s.followed = open != nullptr && s.map == followedMap;
        const std::lock_guard<std::mutex> g (lock);
        found = std::move (sourcesNow);
    };

    const Source* pick = nullptr;
    // At load, the source the song was saved with (a pick by name decides alone): waited for as the one followed, and
    // nothing else followed meanwhile
    if (! chosen.empty())
        pendingKey.clear();
    if (! pendingKey.empty())
    {
        for (const auto& s : sourcesNow)
            if (s.key() == pendingKey && pick == nullptr)
                pick = &s;
        if (pick == nullptr && ++missing <= patience)
        {
            follow (nullptr);
            store();
            return;
        }
        pendingKey.clear();
        missing = 0;
    }
    if (pick == nullptr)
        for (const auto& s : sourcesNow)
            if (allowed (s) && s.map == followedMap)
                pick = &s;
    if (pick == nullptr && ! followedMap.empty() && ++missing <= patience)
    {
        store();
        return;   // the source followed is missing for now: its map stays open
    }
    if (pick == nullptr)
    {
        auto rank = [] (const Source& s) { return s.sameProcess ? 0 : s.sameHost ? 1 : 2; };
        for (const auto& s : sourcesNow)
            if (allowed (s) && (pick == nullptr || rank (s) < rank (*pick)))
                pick = &s;
    }
    missing = 0;
    follow (pick);

    // Retired maps the audio thread is no longer in
    const auto* inUse = hazard.load();
    retired.erase (std::remove_if (retired.begin(), retired.end(), [inUse] (const auto& v) { return v.get() != inUse; }), retired.end());
    store();
}

void KickMapReader::follow (const Source* s)
{
    const std::string map = s != nullptr ? s->map : std::string();
    {
        const std::lock_guard<std::mutex> g (lock);
        followedLabel = s != nullptr ? s->label() : std::string();
        followedKeyNow = s != nullptr ? s->key() : std::string();
    }
    if (map == followedMap && (open != nullptr || map.empty()))
        return;
    auto next = map.empty() ? nullptr : wujiaudio::kickmap::View::open (map);
    if (! map.empty() && next == nullptr)
        return;   // not there yet: tried again on the next read
    live.store (next.get());
    if (open != nullptr)
        retired.push_back (std::move (open));
    open = std::move (next);
    followedMap = map;
}

std::vector<KickMapReader::Source> KickMapReader::sources() const
{
    const std::lock_guard<std::mutex> g (lock);
    return found;
}

std::string KickMapReader::following() const
{
    const std::lock_guard<std::mutex> g (lock);
    return open != nullptr ? followedLabel : std::string();
}

std::string KickMapReader::followedKey() const
{
    const std::lock_guard<std::mutex> g (lock);
    return open != nullptr ? followedKeyNow : std::string();
}

//==============================================================================
KickMapReader::Session::Session (const KickMapReader& r) noexcept : reader (r)
{
    // The hazard: marked, then checked against the live pointer, so a map retired in between is seen as in use
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        const auto* v = reader.live.load();
        reader.hazard.store (v);
        if (reader.live.load() == v)
        {
            view = v;
            return;
        }
    }
    reader.hazard.store (nullptr);
}

KickMapReader::Session::~Session()
{
    reader.hazard.store (nullptr);
}

bool KickMapReader::Session::connected() const noexcept
{
    if (view == nullptr)
        return false;
    const auto s = view->state();
    return s.valid && wujiaudio::kickmap::clockUs() - s.heartbeatUs < 2000000;
}

int KickMapReader::Session::kicks (double from, double to, WUJA_KICKMAP_NAMESPACE::LinkKick* out, int max) const noexcept
{
    if (view == nullptr || max <= 0)
        return 0;
    std::array<wujiaudio::kickmap::Hit, 64> hits;
    const int n = view->hits (from, to, hits.data(), std::min (max, (int) hits.size()));
    for (int i = 0; i < n; ++i)
        out[i] = { hits[(size_t) i].ppq, hits[(size_t) i].velocity, hits[(size_t) i].punchSeconds, hits[(size_t) i].kickSeconds };
    return n;
}
}
