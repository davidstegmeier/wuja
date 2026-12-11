#include "link/LinkReader.h"

#include "FromChars.h"
#include "link/LinkBoard.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace xiao::link
{
namespace
{
    namespace board = wujiaudio::linkboard;

    std::uint16_t bits (std::initializer_list<int> semitones)
    {
        unsigned b = 0;
        for (const int s : semitones)
            b |= 1u << s;
        return (std::uint16_t) b;
    }

    std::string field (const board::Fields& fields, const char* key)
    {
        const auto it = fields.find (key);
        return it == fields.end() ? std::string() : it->second;
    }

    std::string trim (const std::string& s)
    {
        const auto first = s.find_first_not_of (" \t\r\n");
        if (first == std::string::npos)
            return {};
        return s.substr (first, s.find_last_not_of (" \t\r\n") - first + 1);
    }

    std::string upper (std::string s)
    {
        for (auto& c : s)
            if (c >= 'a' && c <= 'z')
                c = (char) (c - 'a' + 'A');
        return s;
    }

    // Numbers as the board writes them ("32.0000"), whatever locale the host has set: from_chars, the whole text or nothing
    bool toNumber (const std::string& text, double& out)
    {
        const auto t = trim (text);
        double v = 0.0;
        const auto [end, error] = portable::fromChars (t.data(), t.data() + t.size(), v);
        if (t.empty() || error != std::errc() || end != t.data() + t.size() || ! std::isfinite (v))
            return false;
        out = v;
        return true;
    }

    bool toInteger (const std::string& text, int& out)
    {
        const auto t = trim (text);
        int v = 0;
        const auto [end, error] = std::from_chars (t.data(), t.data() + t.size(), v);
        if (t.empty() || error != std::errc() || end != t.data() + t.size())
            return false;
        out = v;
        return true;
    }

    std::string numberText (double v, int decimals)
    {
        char buffer[64];
        const auto result = portable::toCharsFixed (buffer, buffer + sizeof (buffer), v, decimals);
        std::string s (buffer, result.ptr);
        if (s.find ('.') != std::string::npos)
        {
            while (s.back() == '0')
                s.pop_back();
            if (s.back() == '.')
                s.pop_back();
        }
        return s;
    }

    std::vector<std::string> split (const std::string& list)
    {
        std::vector<std::string> out;
        size_t start = 0;
        while (start <= list.size())
        {
            auto end = list.find (',', start);
            if (end == std::string::npos)
                end = list.size();
            if (auto item = trim (list.substr (start, end - start)); ! item.empty())
                out.push_back (std::move (item));
            start = end + 1;
        }
        return out;
    }

    // Ascending, distinct, at most `most`
    void tidy (std::vector<double>& beats, int most)
    {
        std::sort (beats.begin(), beats.end());
        beats.erase (std::unique (beats.begin(), beats.end(), [] (double a, double b) { return std::abs (a - b) < 1.0e-6; }),
                     beats.end());
        if (beats.size() > (size_t) most)
            beats.resize ((size_t) most);
    }

    // "96.0000,224.0000": the numbers that are finite, not negative and not past maxBeats
    std::vector<double> beatsOf (const std::string& list, int most)
    {
        std::vector<double> out;
        for (const auto& item : split (list))
            if (double v = 0.0; toNumber (item, v) && v >= 0.0 && v <= maxBeats)
                out.push_back (v);
        tidy (out, most);
        return out;
    }

    std::string beatList (const std::vector<double>& beats)
    {
        std::string out;
        for (const double b : beats)
            out += (out.empty() ? "" : ",") + numberText (b, 6);
        return out;
    }

    int scaleOf (std::uint16_t notes) noexcept
    {
        for (int i = 0; i < numScales; ++i)
            if (scales[(size_t) i].notes == notes)
                return i;
        return -1;
    }

    // A root as an index (0 = C) or a name ("A", "F#", "Bb"), -1 for neither
    int rootOf (const std::string& text)
    {
        if (int i = -1; toInteger (text, i))
            return i >= 0 && i < 12 ? i : -1;
        const auto t = upper (trim (text));
        if (t.empty() || t.size() > 2)
            return -1;
        static constexpr int naturals[] = { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
        if (t[0] < 'A' || t[0] > 'G')
            return -1;
        int r = naturals[t[0] - 'A'];
        if (t.size() == 2)
        {
            if (t[1] == '#')
                ++r;
            else if (t[1] == 'B')
                --r;
            else
                return -1;
        }
        return (r + 12) % 12;
    }

    // A scale's notes from its degrees ("0,2,3,5,7,8,10"): every item 0..11, the root among them; 0 for anything else
    std::uint16_t notesOf (const std::string& degrees)
    {
        unsigned b = 0;
        for (const auto& item : split (degrees))
        {
            int d = -1;
            if (! toInteger (item, d) || d < 0 || d > 11)
                return 0;
            b |= 1u << d;
        }
        return (b & 1u) != 0 ? (std::uint16_t) b : 0;
    }

    // A scale's notes from its name (WUJI's, TUNE's, a few others) or WUJI's index (0..6 only: an index WUJI adds later may
    // mean another scale than TUNE's of that number); 0 for neither
    std::uint16_t notesOfScale (const std::string& text)
    {
        if (int i = -1; toInteger (text, i))
            return i >= 0 && i < numWujiScales ? scales[(size_t) i].notes : 0;
        const auto t = upper (trim (text));
        for (const auto& s : scales)
            if (t == s.name)
                return s.notes;
        struct Alias { const char* name; int scale; };
        static constexpr Alias aliases[] = { { "NATURAL MINOR", 0 }, { "AEOLIAN", 0 }, { "PHRYGIAN DOMINANT", 3 },
                                             { "IONIAN", 4 }, { "MAJOR PENT", 7 }, { "MINOR PENT", 8 } };
        for (const auto& a : aliases)
            if (t == a.name)
                return scales[(size_t) a.scale].notes;
        return 0;
    }

    // A board text's version: missing (a text from before the field) or 1 (1.x too: added fields only) is this reader's
    bool knownVersion (const std::string& version)
    {
        const auto t = trim (version);
        if (t.empty())
            return true;
        const auto major = t.substr (0, t.find ('.'));
        int v = 0;
        return toInteger (major, v) && v == boardVersion;
    }

    std::string bar (double beats, double beatsPerBar)
    {
        const double b = beats / std::max (1.0e-9, beatsPerBar) + 1.0;
        return std::abs (b - std::round (b)) < 1.0e-6 ? std::to_string ((long long) std::llround (b)) : numberText (b, 2);
    }

    std::string bars (const std::vector<double>& drops, double beatsPerBar)
    {
        std::string out = drops.size() == 1 ? "BAR " : "BARS ";
        for (size_t i = 0; i < drops.size() && i < 3; ++i)
            out += (i == 0 ? "" : ", ") + bar (drops[i], beatsPerBar);
        if (drops.size() > 3)
            out += " ...";
        return out;
    }

    std::string plural (int n, const char* one, const char* many)
    {
        return std::to_string (n) + " " + (n == 1 ? one : many);
    }
}

//==============================================================================
const std::array<ScaleName, numScales> scales { {
    { "MINOR", bits ({ 0, 2, 3, 5, 7, 8, 10 }) },
    { "HARMONIC MINOR", bits ({ 0, 2, 3, 5, 7, 8, 11 }) },
    { "PHRYGIAN", bits ({ 0, 1, 3, 5, 7, 8, 10 }) },
    { "PHRYGIAN DOM", bits ({ 0, 1, 4, 5, 7, 8, 10 }) },
    { "MAJOR", bits ({ 0, 2, 4, 5, 7, 9, 11 }) },
    { "DORIAN", bits ({ 0, 2, 3, 5, 7, 9, 10 }) },
    { "CHROMATIC", bits ({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }) },
    { "MAJOR PENTATONIC", bits ({ 0, 2, 4, 7, 9 }) },
    { "MINOR PENTATONIC", bits ({ 0, 3, 5, 7, 10 }) },
} };

const char* rootName (int root) noexcept
{
    static constexpr const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return root >= 0 && root < 12 ? names[root] : "?";
}

std::string keyName (const Key& key)
{
    if (! key.valid())
        return {};
    return std::string (rootName (key.root)) + " " + (key.scale >= 0 && key.scale < numScales ? scales[(size_t) key.scale].name : "CUSTOM");
}

Key parseKey (const std::string& root, const std::string& scale, const std::string& notes, const std::string& a4)
{
    Key key;
    const int r = rootOf (root);
    std::uint16_t n = notesOf (notes);   // the notes themselves first: they need no table
    if (n == 0)
        n = notesOfScale (scale);
    if (r < 0 || n == 0)
        return {};
    key.root = r;
    key.notes = n;
    key.scale = scaleOf (n);
    if (double hz = 0.0; toNumber (a4, hz))
        key.a4 = (float) std::clamp (hz, (double) minA4, (double) maxA4);
    return key;
}

double Song::firstDropFrom (double beats) const noexcept
{
    for (int i = 0; i < std::clamp (numDrops, 0, maxDrops); ++i)
        if (drops[(size_t) i] >= beats - 1.0e-9)
            return drops[(size_t) i];
    return -1.0;
}

double Song::buildProgress (double beats) const noexcept
{
    double progress = -1.0;
    if (buildLength <= 0.0)
        return progress;
    for (int i = 0; i < std::clamp (numBuilds, 0, maxBuilds); ++i)
        if (const double start = builds[(size_t) i]; beats >= start && beats < start + buildLength)
            progress = (beats - start) / buildLength;   // overlapping builds: the one started last
    return progress;
}

//==============================================================================
Board collect (const std::vector<board::Entry>& entries, std::uint32_t thisProcess, const std::string& thisHost, const Self& self)
{
    Board out;
    for (const auto& entry : entries)
    {
        const auto fields = board::parse (entry.text);
        const auto kindText = field (fields, "kind");
        if (kindText != "WUJI" && kindText != "KAI" && kindText != "XIAO")
            continue;   // another plugin's text: not a source of XIAO's
        if (kindText == "XIAO")
        {
            // This XIAO's own text, in its slot or by its process and instance in any: never a source of its own
            double pidValue = -1.0, instanceValue = -1.0;
            const bool itself = entry.slot == self.slot
                || (toNumber (field (fields, "pid"), pidValue) && toNumber (field (fields, "instance"), instanceValue)
                    && self.instance != 0 && pidValue == (double) self.process && instanceValue == (double) self.instance);
            if (itself)
                continue;
        }
        if (const auto version = field (fields, "board"); ! knownVersion (version))
        {
            if (out.newer++ == 0)
                out.newerVersion = trim (version);
            continue;
        }
        const auto kind = kindText == "WUJI" ? Kind::wuji : kindText == "KAI" ? Kind::kai : Kind::xiao;
        ++(kind == Kind::wuji ? out.wujis : kind == Kind::kai ? out.kais : out.xiaos);

        const auto group = kind == Kind::wuji ? trim (field (fields, "group")) : std::string();
        const auto name = trim (field (fields, "name"));
        const auto id = kind == Kind::kai ? "kai:" + name : kind == Kind::xiao ? "xiao:" + name
                      : ! group.empty() ? "group:" + group : "track:" + name;
        if (auto it = std::find_if (out.sources.begin(), out.sources.end(), [&id] (const Source& s) { return s.id == id; });
            it != out.sources.end())
        {
            ++it->instances;   // another member of the group: it shows the same key and builds
            continue;
        }

        Source s;
        s.id = id;
        s.name = group.empty() ? name : group;
        s.kind = kind;
        s.isGroup = ! group.empty();
        s.host = field (fields, "host");
        double pidValue = 0.0;
        if (toNumber (field (fields, "pid"), pidValue) && pidValue >= 0.0 && pidValue <= 4294967295.0)
            s.sameProcess = (std::uint32_t) pidValue == thisProcess;
        s.sameHost = s.sameProcess || (! thisHost.empty() && s.host == thisHost);
        s.instances = 1;

        if (kind == Kind::wuji)
        {
            s.key = parseKey (field (fields, "key.root"), field (fields, "key.scale"), field (fields, "key.notes"),
                              field (fields, "key.a4"));
            const auto builds = beatsOf (field (fields, "build.placements"), maxBuilds);
            if (double length = 0.0; ! builds.empty() && toNumber (field (fields, "build.length"), length) && length > 0.0
                                     && length <= maxBeats)
            {
                s.buildLength = length;
                s.builds = builds;
                for (const double start : builds)
                    s.drops.push_back (start + length);
            }
            for (const double start : beatsOf (field (fields, "drop.placements"), maxDrops))
                s.drops.push_back (start);
        }
        else
            s.drops = beatsOf (field (fields, "drops"), maxDrops);   // KAI's and XIAO's: their own drops only
        tidy (s.drops, maxDrops);
        out.sources.push_back (std::move (s));
    }
    return out;
}

//==============================================================================
std::string LinkReader::toText (const Kept& k)
{
    board::Fields f { { "v", "1" } };
    if (! k.keyFrom.empty())
    {
        f["key.from"] = k.keyFrom;
        f["key.source"] = k.keyName;
    }
    if (k.key.valid())
    {
        f["key.root"] = std::to_string (k.key.root);
        f["key.notes"] = std::to_string (k.key.notes);
        f["key.a4"] = numberText (k.key.a4, 2);
    }
    if (! k.dropFrom.empty())
    {
        f["drop.from"] = k.dropFrom;
        f["drop.source"] = k.dropName;
    }
    if (! k.drops.empty())
        f["drops"] = beatList (k.drops);
    if (k.buildLength > 0.0 && ! k.builds.empty())
    {
        f["build.length"] = numberText (k.buildLength, 6);
        f["build.placements"] = beatList (k.builds);
    }
    return board::format (f);
}

LinkReader::Kept LinkReader::fromText (const std::string& text)
{
    Kept k;
    const auto f = board::parse (text);
    if (field (f, "v") != "1")
        return k;
    k.keyFrom = field (f, "key.from");
    k.keyName = field (f, "key.source");
    k.dropFrom = field (f, "drop.from");
    k.dropName = field (f, "drop.source");
    int root = -1, notes = 0;
    if (toInteger (field (f, "key.root"), root) && toInteger (field (f, "key.notes"), notes) && root >= 0 && root < 12
        && notes > 0 && notes < 4096 && (notes & 1) != 0)
    {
        k.key.root = root;
        k.key.notes = (std::uint16_t) notes;
        k.key.scale = scaleOf (k.key.notes);
        if (double hz = 0.0; toNumber (field (f, "key.a4"), hz))
            k.key.a4 = (float) std::clamp (hz, (double) minA4, (double) maxA4);
    }
    k.drops = beatsOf (field (f, "drops"), maxDrops);
    if (double length = 0.0; toNumber (field (f, "build.length"), length) && length > 0.0 && length <= maxBeats)
    {
        k.builds = beatsOf (field (f, "build.placements"), maxBuilds);
        if (! k.builds.empty())
            k.buildLength = length;
    }
    return k;
}

void LinkReader::handOver (const Kept& k)
{
    Song s;
    s.key = k.key.valid() ? k.key : Key {};
    s.numDrops = std::min ((int) k.drops.size(), maxDrops);
    std::copy (k.drops.begin(), k.drops.begin() + s.numDrops, s.drops.begin());
    if (k.buildLength > 0.0)
    {
        s.buildLength = k.buildLength;
        s.numBuilds = std::min ((int) k.builds.size(), maxBuilds);
        std::copy (k.builds.begin(), k.builds.begin() + s.numBuilds, s.builds.begin());
    }

    const std::lock_guard<std::mutex> lock (writing);
    const bool same = s.key == handed.key && s.numDrops == handed.numDrops && s.numBuilds == handed.numBuilds
                   && s.buildLength == handed.buildLength && std::equal (s.drops.begin(), s.drops.end(), handed.drops.begin())
                   && std::equal (s.builds.begin(), s.builds.end(), handed.builds.begin());
    if (same)
        return;   // the audio thread's copy stays untouched, and its reads stay one load each
    const auto before = sequence.load (std::memory_order_relaxed);
    sequence.store (before + 1, std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_release);
    root.store (s.key.root, std::memory_order_relaxed);
    scale.store (s.key.scale, std::memory_order_relaxed);
    notes.store (s.key.notes, std::memory_order_relaxed);
    a4.store (s.key.a4, std::memory_order_relaxed);
    for (int i = 0; i < maxDrops; ++i)
        drops[(size_t) i].store (s.drops[(size_t) i], std::memory_order_relaxed);
    numDrops.store (s.numDrops, std::memory_order_relaxed);
    for (int i = 0; i < maxBuilds; ++i)
        builds[(size_t) i].store (s.builds[(size_t) i], std::memory_order_relaxed);
    numBuilds.store (s.numBuilds, std::memory_order_relaxed);
    buildLength.store (s.buildLength, std::memory_order_relaxed);
    auto after = before + 2;
    if (after == 0)
        after = 2;   // 0 is "nothing handed yet"
    sequence.store (after, std::memory_order_release);
    handed = s;
}

bool LinkReader::read (Song& out) const noexcept
{
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        const auto before = sequence.load (std::memory_order_acquire);
        if ((before & 1u) != 0)
            continue;   // being written: a few hundred nanoseconds
        if (before == out.generation)
            return false;
        Song copy;
        copy.key.root = root.load (std::memory_order_relaxed);
        copy.key.scale = scale.load (std::memory_order_relaxed);
        copy.key.notes = (std::uint16_t) notes.load (std::memory_order_relaxed);
        copy.key.a4 = a4.load (std::memory_order_relaxed);
        copy.numDrops = std::clamp (numDrops.load (std::memory_order_relaxed), 0, maxDrops);
        for (int i = 0; i < copy.numDrops; ++i)
            copy.drops[(size_t) i] = drops[(size_t) i].load (std::memory_order_relaxed);
        copy.numBuilds = std::clamp (numBuilds.load (std::memory_order_relaxed), 0, maxBuilds);
        for (int i = 0; i < copy.numBuilds; ++i)
            copy.builds[(size_t) i] = builds[(size_t) i].load (std::memory_order_relaxed);
        copy.buildLength = buildLength.load (std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_acquire);
        if (sequence.load (std::memory_order_relaxed) != before)
            continue;
        copy.generation = before;
        out = copy;   // only a whole, checked copy reaches `out`
        return true;
    }
    return false;     // being written all along (a writer stopped in the middle): `out` stays as it was
}

//==============================================================================
void LinkReader::setHost (std::string description)
{
    host = std::move (description);
}

LinkReader::Saved LinkReader::store() const
{
    const std::lock_guard<std::mutex> lock (textLock);
    return { picked[0], picked[1], keptText };
}

void LinkReader::restore (const Saved& saved)
{
    {
        const std::lock_guard<std::mutex> lock (textLock);
        picked[0] = saved.keySource;
        picked[1] = saved.dropSource;
        keptText = fromText (saved.kept) == Kept {} ? std::string() : saved.kept;
    }
    restored = true;
    handOver (fromText (saved.kept));   // what the song kept plays at once, before any source shows on the board
}

void LinkReader::pick (Follow which, const std::string& id)
{
    {
        const std::lock_guard<std::mutex> lock (textLock);
        picked[(int) which] = id;
    }
    missed[(int) which] = 0;
    update (lastWants, lastBeatsPerBar);
}

const Source* LinkReader::follow (Follow which, const std::string& pickedId, const std::string& keptFrom, int& missedReads) const
{
    auto find = [this] (const std::string& id) -> const Source*
    {
        for (const auto& s : found.sources)
            if (s.id == id)
                return &s;
        return nullptr;
    };
    if (! pickedId.empty())
        return find (pickedId);

    // AUTO: the source it followed, waited for while it is missing for a few seconds; else the nearest that gives it
    if (! keptFrom.empty())
    {
        if (const auto* s = find (keptFrom))
            return s;
        missedReads = std::min (missedReads + 1, autoPatience);
        if (missedReads < autoPatience)
            return nullptr;
    }
    const Source* best = nullptr;
    int bestRank = 1 << 30;
    for (const auto& s : found.sources)
    {
        const bool gives = which == Follow::key ? s.kind == Kind::wuji && s.key.valid() : ! s.drops.empty();
        if (! gives)
            continue;
        const int near = s.sameProcess ? 0 : s.sameHost ? 1 : 2;
        const int kind = s.kind == Kind::xiao ? 3 : s.kind == Kind::kai ? 2 : s.isGroup ? 0 : 1;
        if (const int rank = near * 4 + kind; rank < bestRank)
        {
            best = &s;
            bestRank = rank;
        }
    }
    return best;
}

void LinkReader::update (Wants wants, double beatsPerBar)
{
    lastWants = wants;
    lastBeatsPerBar = beatsPerBar > 0.0 && std::isfinite (beatsPerBar) ? beatsPerBar : 4.0;
    if (restored.exchange (false))
        missed[0] = missed[1] = 0;

    Kept kept;
    std::string keptRead, pickedNow[2];
    {
        const std::lock_guard<std::mutex> lock (textLock);
        keptRead = keptText;
        if (wants.key || wants.drop || wants.list)
            kept = fromText (keptText);
        pickedNow[0] = picked[0];
        pickedNow[1] = picked[1];
    }

    Status next;
    next.key.pick = pickedNow[0];
    next.drop.pick = pickedNow[1];
    if (! (wants.key || wants.drop || wants.list))
    {
        // Nothing wants the link: the board is not touched (never opened, if nothing has opened it in this binary)
        next.key.message = "TUNE takes its key from LINK only while its key source is LINK.";
        next.drop.message = "CLEAR TO DROP follows LINK only while its drop comes from LINK.";
        next.keyLabel = "LINK";
        next.dropLabel = "LINK";
        now = std::move (next);
        return;
    }

    const bool onBoard = board::available();
    found = collect (board::read(), board::processId(), host, self);
    next.wujis = found.wujis;
    next.kais = found.kais;
    next.xiaos = found.xiaos;
    next.newer = found.newer;

    int wujiSources = 0, kaiSources = 0, xiaoSources = 0;
    for (const auto& s : found.sources)
        ++(s.kind == Kind::wuji ? wujiSources : s.kind == Kind::kai ? kaiSources : xiaoSources);
    auto shownAs = [&] (const Source& s)
    {
        const bool alone = s.kind == Kind::wuji ? wujiSources == 1 : s.kind == Kind::kai ? kaiSources == 1 : xiaoSources == 1;
        const std::string kind = s.kind == Kind::wuji ? "WUJI" : s.kind == Kind::kai ? "KAI" : "XIAO";
        return alone || s.name.empty() ? kind : kind + " " + s.name;
    };

    Kept after = kept;
    const Source* keySource = nullptr;
    const Source* dropSource = nullptr;
    if (wants.key)
    {
        keySource = follow (Follow::key, pickedNow[0], kept.keyFrom, missed[0]);
        if (keySource != nullptr)
        {
            missed[0] = 0;
            after.keyFrom = keySource->id;
            after.keyName = keySource->name;
            after.key = keySource->kind == Kind::wuji ? keySource->key : Key {};
        }
    }
    if (wants.drop)
    {
        dropSource = follow (Follow::drop, pickedNow[1], kept.dropFrom, missed[1]);
        if (dropSource != nullptr)
        {
            missed[1] = 0;
            after.dropFrom = dropSource->id;
            after.dropName = dropSource->name;
            after.drops = dropSource->drops;
            after.builds = dropSource->builds;
            after.buildLength = dropSource->buildLength;
        }
    }

    const std::string newerNote = found.newer == 0 ? std::string()
        : " " + plural (found.newer, "instance shows", "instances show") + " a newer link board (board=" + found.newerVersion
              + "): this SHIV can't read it, an update of SHIV can.";

    // The key
    next.keyValue = after.key;
    next.key.source = after.keyName;
    next.key.sourceId = after.keyFrom;
    const auto keyText = keyName (after.key);
    if (! wants.key)
    {
        next.key.state = State::off;
        next.key.message = "TUNE takes its key from LINK only while its key source is LINK.";
        next.keyLabel = "LINK";
    }
    else
    {
        next.key.pickMissing = keySource == nullptr && ! pickedNow[0].empty();
        next.key.state = keySource != nullptr ? State::live : ! onBoard ? State::noBoard
                       : after.key.valid() ? State::kept : State::none;
        std::string message;
        if (! onBoard)
            message = "This host process can't open the link board, so LINK sees no WUJI. ";
        if (keySource != nullptr && after.key.valid())
        {
            next.keyLabel = "LINK: " + shownAs (*keySource) + " \xc2\xb7 " + keyText;
            message += "TUNE follows " + shownAs (*keySource) + "'s key: " + keyText + " (A4 = " + numberText (after.key.a4, 2)
                     + " Hz).";
        }
        else if (keySource != nullptr)
        {
            next.keyLabel = "LINK: " + shownAs (*keySource) + " \xc2\xb7 NO KEY";
            message += shownAs (*keySource) + " shows no key on the link board (a WUJI that shows only its FX LINK there: "
                       "docs/LINK.md), so TUNE plays the menu's key.";
        }
        else if (after.key.valid())
        {
            next.keyLabel = "LINK: " + keyText + " \xc2\xb7 KEPT";
            message += (after.keyName.empty() ? std::string ("Its WUJI") : after.keyName)
                     + " shows nowhere now: TUNE keeps the key it gave last, " + keyText + ".";
        }
        else if (! onBoard)
        {
            next.keyLabel = "LINK: NO BOARD";
            message += "TUNE plays the menu's key.";
        }
        else if (found.wujis > 0)
        {
            next.keyLabel = "LINK: WUJI \xc2\xb7 NO KEY";
            message += "No WUJI shows a key on the link board (WUJI shows only its FX LINK there so far: docs/LINK.md), so "
                       "TUNE plays the menu's key.";
        }
        else
        {
            next.keyLabel = "LINK: NO WUJI";
            message += "No WUJI shows on the link board, so TUNE plays the menu's key.";
        }
        if (next.key.pickMissing)
            message += " The WUJI picked shows nowhere now.";
        next.key.message = message + newerNote;
    }

    // The drop
    next.drops = after.drops;
    next.drop.source = after.dropName;
    next.drop.sourceId = after.dropFrom;
    if (! wants.drop)
    {
        next.drop.state = State::off;
        next.drop.message = "CLEAR TO DROP follows LINK only while its drop comes from LINK.";
        next.dropLabel = "LINK";
    }
    else
    {
        next.drop.pickMissing = dropSource == nullptr && ! pickedNow[1].empty();
        next.drop.state = dropSource != nullptr ? State::live : ! onBoard ? State::noBoard
                        : ! after.drops.empty() ? State::kept : State::none;
        std::string message;
        if (! onBoard)
            message = "This host process can't open the link board, so LINK sees no WUJI, KAI or other SHIV. ";
        if (dropSource != nullptr && ! after.drops.empty())
        {
            next.dropLabel = "LINK: " + shownAs (*dropSource) + " \xc2\xb7 " + bars (after.drops, lastBeatsPerBar);
            message += "CLEAR TO DROP follows " + shownAs (*dropSource) + ": the drop on " + bars (after.drops, lastBeatsPerBar)
                     + ".";
        }
        else if (dropSource != nullptr)
        {
            next.dropLabel = "LINK: " + shownAs (*dropSource) + " \xc2\xb7 NO DROP";
            message += shownAs (*dropSource)
                       + (dropSource->kind == Kind::wuji ? " shows no drop (its BUILD and DROP are not placed)" : " shows no drop now")
                       + ", so CLEAR TO DROP takes the bars typed in.";
        }
        else if (! after.drops.empty())
        {
            next.dropLabel = "LINK: " + bars (after.drops, lastBeatsPerBar) + " \xc2\xb7 KEPT";
            message += (after.dropName.empty() ? std::string ("Its source") : after.dropName)
                     + " shows nowhere now: the drops it gave last play.";
        }
        else if (! onBoard)
        {
            next.dropLabel = "LINK: NO BOARD";
            message += "CLEAR TO DROP takes the bars typed in.";
        }
        else
        {
            next.dropLabel = "LINK: NO DROP";
            message += "No WUJI, KAI or other SHIV shows a drop on the link board, so CLEAR TO DROP takes the bars typed in.";
        }
        if (next.drop.pickMissing)
            message += " The source picked shows nowhere now.";
        next.drop.message = message + newerNote;
    }

    now = std::move (next);

    // The kept text and the audio thread's copy together, under the lock: a restore() since the kept text was read stands
    // (it has handed its song over; the next read starts from it), and one that comes after hands its song over after this
    const std::lock_guard<std::mutex> lock (textLock);
    if (keptText != keptRead)
        return;
    if (after != kept)
        keptText = toText (after);
    handOver (after);
}
}
