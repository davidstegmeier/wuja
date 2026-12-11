#include "link/VocalMapReader.h"

#include "link/LinkBoard.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace xiao::vocalmap
{
namespace board = wujiaudio::linkboard;

namespace
{
    std::string numberText (double v)
    {
        char text[48];
        std::snprintf (text, sizeof (text), "%.10g", v);
        return text;
    }

    bool toInteger (const std::string& text, long long& out)
    {
        if (text.empty())
            return false;
        char* end = nullptr;
        out = std::strtoll (text.c_str(), &end, 10);
        return end != nullptr && *end == '\0';
    }

    // At most 128 bytes, not cut inside a UTF-8 character (WUJI's names stop there too)
    std::string shortened (std::string text)
    {
        constexpr std::size_t most = 128;
        if (text.size() <= most)
            return text;
        std::size_t cut = most;
        while (cut > 0 && ((unsigned char) text[cut] & 0xc0u) == 0x80u)
            --cut;
        text.resize (cut);
        return text;
    }

    std::string field (const board::Fields& f, const char* key)
    {
        const auto it = f.find (key);
        return it != f.end() ? it->second : std::string();
    }

    // One XIAO's frame into the combined result: each band the loudest, voiced the surest, the level and the pitch the
    // loudest XIAO's
    void combine (VocalMapReader::Result& r, const VocalFrame& f, Found found) noexcept
    {
        if (r.sources++ == 0)
        {
            r.frame = f;
            r.found = found;
            return;
        }
        for (int b = 0; b < numBands; ++b)
            r.frame.bandsDb[b] = std::max (r.frame.bandsDb[b], f.bandsDb[b]);
        r.frame.voiced = std::max (r.frame.voiced, f.voiced);
        r.frame.pass = std::max (r.frame.pass, f.pass);
        if (f.levelDb > r.frame.levelDb)
        {
            r.frame.levelDb = f.levelDb;
            r.frame.pitchHz = f.pitchHz;
        }
        if (found == Found::older)
            r.found = Found::older;
    }
}

//==============================================================================
std::string Published::name() const
{
    if (! track.empty())
        return shortened (track);
    return "SHIV " + (tag.empty() ? std::to_string (instance) : tag);
}

const char* roleText (Role r) noexcept
{
    switch (r)
    {
        case Role::double_: return "double";
        case Role::backing: return "backing";
        case Role::adlib:   return "adlib";
        case Role::lead:    break;
    }
    return "lead";
}

std::string boardText (const Published& p)
{
    // The drops as WUJI and KAI write beats: "128.0000,192.0000", ascending (a reader tidies them again). The field is
    // always there, empty when there are none: KAI counts an XIAO as a drop source only when it is
    std::string drops;
    for (std::size_t i = 0; i < p.drops.size() && i < (std::size_t) maxPublishedDrops; ++i)
    {
        char beat[48];
        std::snprintf (beat, sizeof (beat), "%.4f", p.drops[i]);
        drops += (i == 0 ? "" : ",") + std::string (beat);
    }
    return board::format ({ { "kind", "XIAO" },
                            { "board", "1" },
                            { "pid", std::to_string (p.pid) },
                            { "host", shortened (p.host) },
                            { "instance", std::to_string (p.instance) },
                            { "name", p.name() },
                            { "track", shortened (p.track) },
                            { "map", p.map },
                            { "map.version", std::to_string (p.version) },
                            { "rate", numberText (p.sampleRate) },
                            { "hop", std::to_string (p.hop) },
                            { "pass", std::to_string (p.pass) },
                            { "position", std::to_string (p.position) },
                            { "drops", drops },
                            { "role", roleText (p.role) } });
}

bool fromBoard (const std::string& text, Published& out)
{
    const auto f = board::parse (text);
    if (field (f, "kind") != "XIAO")
        return false;
    long long pid = 0, instance = 0, version = 0, hop = 0, pass = 0, position = -1;
    if (! toInteger (field (f, "pid"), pid) || ! toInteger (field (f, "instance"), instance)
        || ! toInteger (field (f, "map.version"), version) || ! toInteger (field (f, "hop"), hop))
        return false;
    if (version != layoutVersion || pid < 0 || pid > 0xffffffffll || instance <= 0 || instance > 0xffffffffll)
        return false;
    const auto rateText = field (f, "rate");
    char* end = nullptr;
    const double rate = std::strtod (rateText.c_str(), &end);
    if (rateText.empty() || end == nullptr || *end != '\0' || ! (rate > 0.0) || rate > 1.0e6 || hop != hopFor (rate))
        return false;
    const auto map = field (f, "map");
    if (map.empty() || map.size() > 200)
        return false;
    if (! toInteger (field (f, "pass"), pass) || pass < 0 || pass > 0xffffffffll)
        pass = 0;
    if (! toInteger (field (f, "position"), position))
        position = -1;
    out.pid = (std::uint32_t) pid;
    out.instance = (std::uint32_t) instance;
    out.host = field (f, "host");
    out.track = field (f, "track");
    // The tag: what follows "SHIV " in the name, while there is no track name ("XIAO " from a build before the rename, 9
    // November 2026, which may still be installed beside it)
    out.tag.clear();
    if (const auto shownName = field (f, "name"); out.track.empty() && shownName.size() == 9
                                                  && (shownName.rfind ("SHIV ", 0) == 0 || shownName.rfind ("XIAO ", 0) == 0)
                                                  && shownName.find_first_not_of ("0123456789ABCDEF", 5) == std::string::npos)
        out.tag = shownName.substr (5);
    out.map = map;
    out.version = (int) version;
    out.sampleRate = rate;
    out.hop = (int) hop;
    out.pass = (std::uint32_t) pass;
    out.position = position;
    // The drops (only XIAO's LinkReader uses them; the companion's reader takes the map): what reads, the rest left out
    out.drops.clear();
    const auto dropsText = field (f, "drops");
    for (std::size_t from = 0; from < dropsText.size() && (int) out.drops.size() < maxPublishedDrops;)
    {
        const auto comma = std::min (dropsText.find (',', from), dropsText.size());
        const auto item = dropsText.substr (from, comma - from);
        char* stop = nullptr;
        const double beat = std::strtod (item.c_str(), &stop);
        if (! item.empty() && stop != nullptr && *stop == '\0' && std::isfinite (beat) && beat >= 0.0)
            out.drops.push_back (beat);
        from = comma + 1;
    }
    // The ROLE (an XIAO from before shows none: a lead, as it was)
    const auto role = field (f, "role");
    out.role = role == "double" ? Role::double_ : role == "backing" ? Role::backing : role == "adlib" ? Role::adlib : Role::lead;
    return true;
}

//==============================================================================
VocalMapReader::VocalMapReader()
{
    owned.reserve (maxXiaos);
    retired.reserve (2 * maxXiaos);
}

VocalMapReader::~VocalMapReader() = default;

void VocalMapReader::update()
{
    update (board::read());
}

void VocalMapReader::update (const std::vector<board::Entry>& entries)
{
    // What the audio thread can't be reading any more goes first: once it is out of the table that is not live, nothing
    // retired (only ever in that table) can be reached
    const int live = current.load (std::memory_order_seq_cst), spare = 1 - live;
    const bool spareFree = reading.load (std::memory_order_seq_cst) != spare;
    if (spareFree)
        retired.clear();

    std::vector<Xiao> now;
    for (const auto& e : entries)
    {
        Published p;
        if (! fromBoard (e.text, p))
            continue;
        if (std::any_of (now.begin(), now.end(), [&p] (const Xiao& x) { return x.shown.id() == p.id(); }))
            continue;   // shown twice (a writer that took a new slot): the first
        now.push_back ({ p, false });
    }

    // The maps wanted: every XIAO at the companion's rate, the first maxXiaos of them. The ones open stay open; new ones
    // are opened only when the table can be swapped now.
    const auto same = [] (const Owned& o, const Published& p) { return o.id == p.id() && o.name == p.map; };
    std::vector<Owned> next;
    next.reserve (maxXiaos);
    bool changed = false;
    for (auto& x : now)
    {
        if (rate > 0.0 && std::abs (x.shown.sampleRate - rate) > 0.5)
            continue;
        if ((int) next.size() == maxXiaos)
            break;
        if (auto it = std::find_if (owned.begin(), owned.end(), [&] (const Owned& o) { return same (o, x.shown); }); it != owned.end())
        {
            if (const bool lead = x.shown.role == Role::lead; it->lead != lead)
            {
                it->lead = lead;   // its ROLE changed: the table again
                changed = true;
            }
            next.push_back (std::move (*it));
            owned.erase (it);
            continue;
        }
        if (! spareFree)
            continue;
        auto view = View::open (x.shown.map);
        if (view == nullptr)
            continue;
        if (const auto s = view->state(); ! s.valid || s.pid != x.shown.pid || s.instance != x.shown.instance)
            continue;   // not that XIAO's map (yet)
        next.push_back ({ x.shown.id(), x.shown.map, std::move (view), x.shown.role == Role::lead });
        changed = true;
    }
    changed = changed || ! owned.empty();   // what is left in owned is gone from the board
    changed = changed || unpublished;       // a ROLE change already taken into owned, waiting for the spare table

    if (changed && spareFree)
    {
        auto& t = tables[(size_t) spare];
        t.count = (int) next.size();
        for (int k = 0; k < maxXiaos; ++k)
        {
            t.views[(size_t) k] = k < t.count ? next[(size_t) k].view.get() : nullptr;
            t.ids[(size_t) k] = k < t.count ? next[(size_t) k].id : 0;
            t.leads[(size_t) k] = k < t.count && next[(size_t) k].lead;
        }
        current.store (spare, std::memory_order_seq_cst);
        for (auto& o : owned)
            retired.push_back (std::move (o));   // still in the old table: freed on a later update
        owned = std::move (next);
        unpublished = false;
    }
    else
    {
        for (auto& o : next)
            owned.push_back (std::move (o));   // as it was: the table the audio thread reads still holds every one
        unpublished = unpublished || changed;   // a ROLE changed is in owned already: next time it would look the same
    }

    for (auto& x : now)
        x.open = std::any_of (owned.begin(), owned.end(), [&] (const Owned& o) { return same (o, x.shown); });
    found = std::move (now);
}

//==============================================================================
VocalMapReader::Session::Session (const VocalMapReader& r) noexcept : reader (r)
{
    int i = r.current.load (std::memory_order_seq_cst);
    const Table* table = nullptr;
    for (int attempt = 0; attempt <= retries; ++attempt)
    {
        r.reading.store (i, std::memory_order_seq_cst);   // the hazard first, then the table checked still live
        const int now = r.current.load (std::memory_order_seq_cst);
        if (now == i)
        {
            table = &r.tables[(size_t) i];
            break;
        }
        i = now;
    }
    if (table == nullptr)
    {
        r.reading.store (-1, std::memory_order_release);   // swapped under it every time: no maps this block
        return;
    }
    count = std::clamp (table->count, 0, maxXiaos);
    for (int k = 0; k < count; ++k)
    {
        views[(size_t) k] = table->views[(size_t) k];
        ids[(size_t) k] = table->ids[(size_t) k];
        leads[(size_t) k] = table->leads[(size_t) k];
        states[(size_t) k] = views[(size_t) k]->state();
    }
}

VocalMapReader::Session::~Session()
{
    reader.reading.store (-1, std::memory_order_release);
}

VocalMapReader::Result VocalMapReader::Session::lookup (std::int64_t songSample, std::uint64_t follow) const noexcept
{
    Result r;
    for (int k = 0; k < count; ++k)
    {
        if (! followed (k, follow))
            continue;   // follow 0: the LEAD XIAOs; else the one followed, whatever its role
        VocalFrame f;
        if (const auto got = views[(size_t) k]->lookup (songSample, states[(size_t) k], f); got != Found::none)
            combine (r, f, got);
    }
    return r;
}

bool VocalMapReader::Session::newestLive (std::int64_t maxAgeUs, LiveFrame& out, std::uint64_t follow) const noexcept
{
    const auto now = clockUs();
    Result r;
    std::uint64_t counter = 0;
    std::int64_t clock = std::numeric_limits<std::int64_t>::min();
    for (int k = 0; k < count; ++k)
    {
        if (! followed (k, follow))
            continue;
        LiveFrame f;
        if (! views[(size_t) k]->newestLive (f) || now - f.clockUs > maxAgeUs)
            continue;
        combine (r, f.frame, Found::current);
        counter = std::max (counter, f.counter);
        clock = std::max (clock, f.clockUs);
    }
    if (r.sources == 0)
        return false;
    out.frame = r.frame;
    out.counter = counter;
    out.clockUs = clock;
    return true;
}
} // namespace xiao::vocalmap
