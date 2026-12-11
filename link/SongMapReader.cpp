#include "link/SongMapReader.h"

#include <cctype>
#include <cstdlib>
#include <sstream>

namespace wujiaudio::songmap
{
namespace
{
    constexpr const char* names[typeCount] { "DJ INTRO", "INTRO", "BUILD", "DROP", "BREAKDOWN", "OUTRO", "DJ OUTRO" };
    constexpr const char* keys[typeCount] { "djintro", "intro", "build", "drop", "breakdown", "outro", "djoutro" };

    std::string squash (const std::string& s)
    {
        std::string out;
        for (const char c : s)
            if (! std::isspace ((unsigned char) c) && c != '_' && c != '-')
                out += (char) std::tolower ((unsigned char) c);
        return out;
    }

    bool digits (const std::string& s)
    {
        if (s.empty() || s.size() > 6)
            return false;
        for (const char c : s)
            if (! std::isdigit ((unsigned char) c))
                return false;
        return true;
    }

    std::string field (const linkboard::Fields& f, const char* key)
    {
        const auto it = f.find (key);
        return it == f.end() ? std::string() : it->second;
    }

    bool whole (const std::string& text, long long& out)
    {
        if (text.empty())
            return false;
        char* end = nullptr;
        const long long v = std::strtoll (text.c_str(), &end, 10);
        if (end == nullptr || *end != '\0')
            return false;
        out = v;
        return true;
    }

    int rank (const std::string& kind) { return kind == "FELONY" ? 0 : kind == "LOCKDOWN" ? 1 : 2; }
}

const char* typeName (int type) { return type >= 0 && type < typeCount ? names[type] : ""; }

int typeByName (const std::string& name)
{
    const auto s = squash (name);
    for (int i = 0; i < typeCount; ++i)
        if (s == keys[i])
            return i;
    if (s == "build2")   // FELONY's first map's slots
        return build;
    if (s == "drop2" || s == "drop3")
        return drop;
    return -1;
}

int Map::add (int type, int bar) noexcept
{
    if (bar < 1 || bar > maxBar || type < 0 || type >= typeCount)
        return -1;
    int i = 0;
    while (i < count && sections[(size_t) i].bar < bar)
        ++i;
    if (i < count && sections[(size_t) i].bar == bar)
    {
        sections[(size_t) i].type = type;
        return i;
    }
    if (count >= maxSections)
        return -1;
    for (int j = count; j > i; --j)
        sections[(size_t) j] = sections[(size_t) j - 1];
    sections[(size_t) i] = { type, bar };
    ++count;
    return i;
}

int Map::at (double bar) const noexcept
{
    int found = -1;
    for (int i = 0; i < count && sections[(size_t) i].bar <= bar; ++i)
        found = i;
    return found;
}

std::string Map::text() const
{
    std::string out;
    for (int i = 0; i < count; ++i)
        out += (i > 0 ? " " : "") + std::to_string (sections[(size_t) i].bar) + ":" + keys[sections[(size_t) i].type];
    return out;
}

Map Map::parse (const std::string& text)
{
    Map map;
    std::istringstream words (text);
    std::string word;
    while (words >> word)
    {
        // "33:drop" (the map's text), or "drop=33" (FELONY's first map's fixed slots)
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
        const int t = typeByName (type);
        if (t < 0 || ! digits (bar))
            continue;
        map.add (t, std::atoi (bar.c_str()));
    }
    return map;
}

bool Map::operator== (const Map& o) const noexcept
{
    if (count != o.count)
        return false;
    for (int i = 0; i < count; ++i)
        if (! (sections[(size_t) i] == o.sections[(size_t) i]))
            return false;
    return true;
}

std::vector<Shown> shown (const std::vector<linkboard::Entry>& entries, int ownSlot)
{
    std::vector<Shown> out;
    for (const auto& e : entries)
    {
        if (e.slot == ownSlot)
            continue;
        const auto f = linkboard::parse (e.text);
        const auto kind = field (f, "kind");
        if (kind != "FELONY" && kind != "LOCKDOWN" && kind != "EXHIBIT")
            continue;
        if (kind != "FELONY" && field (f, "board").rfind ("1", 0) != 0)
            continue;
        if (f.find ("map") == f.end())
            continue;   // a LOCKDOWN that doesn't send; a FELONY too old to show its map
        if (kind == "FELONY" && field (f, "map.on") == "0")
            continue;   // FELONY's map switched off: FELONY itself goes by loudness (AUTO)
        Shown s;
        s.kind = kind;
        s.owner = e.owner;
        s.slot = e.slot;
        long long pid = 0;
        if (! whole (field (f, "pid"), pid) || pid <= 0)
            continue;
        s.pid = (std::uint32_t) pid;
        if (! whole (field (f, "map.rev"), s.rev))
            continue;
        s.name = field (f, "name");
        s.map = Map::parse (field (f, "map"));
        out.push_back (std::move (s));
    }
    return out;
}

bool Follower::update (const std::vector<Shown>& maps, std::uint32_t pid, Map& out, std::string& from)
{
    const Shown* pick = nullptr;
    const Shown* moved = nullptr;
    const Shown* first = nullptr;
    for (const auto& s : maps)
    {
        if (s.pid != pid || s.map.empty())
            continue;
        const auto it = seen.find (s.owner);
        if (it != seen.end() && it->second != s.rev)
            moved = &s;   // edited since the last read
        seen[s.owner] = s.rev;
        if (following && s.owner == followed)
            pick = &s;
        if (first == nullptr || rank (s.kind) < rank (first->kind) || (rank (s.kind) == rank (first->kind) && s.slot < first->slot))
            first = &s;
    }
    if (moved != nullptr)
        pick = moved;
    else if (pick == nullptr && (! following || missing >= patience))
        pick = first;
    if (pick != nullptr)
    {
        following = true;
        followed = pick->owner;
        missing = 0;
        last = pick->map;
        lastFrom = pick->kind + (pick->name.empty() ? std::string() : " " + pick->name);
    }
    else if (following && ++missing > patience)
    {
        following = false;
        last = {};
        lastFrom.clear();
    }
    out = last;
    from = lastFrom;
    return following;
}

void Follower::forget()
{
    *this = {};
}
}
