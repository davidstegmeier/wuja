#pragma once

#include "KickMapPlace.h"   // beside this file: the plugin's namespace (WUJA_KICKMAP_NAMESPACE) and kick types
#include "KickMap.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace wujiaudio::linkboard
{
    struct Entry;
}

// How a plugin finds the kicks it follows on LINK (EVICT's KICK FROM or AUTO, SHIV's UNDER KICK, FELONY's KICK FROM:
// LINK, SCRAM's PUNCH, LOCKDOWN's GLUE): every MUGSHOT (the drum sampler, LIANGU until
// 11 November 2026) and every WUJI with its kick on shows its KICK MAP on the family's link board (kickmap=<name>;
// link/KickMap.h, the same file in all three), and KickMapReader opens the one it follows and reads it for the audio
// thread. MUGSHOT's text says kind=LIANGU (its old name kept as an ID), WUJI's kind=WUJI (board=1.2, since 12 November
// 2026: kickmap= is there while its KICK MODE is not OFF).
//
// - update() (message thread, about 4 Hz) reads the board. It keeps following the source it followed, also while it is
//   missing for up to `patience` reads (a project still loading); else it takes the nearest: in this process, then in
//   this host, then any (EVICT-PLAN.md, stage D's AUTO).
// - A pick by name (setChoice, the window's LINK menu; saved with the song as linkSource): only sources of that kind on a
//   track of that name are followed, and none while there is none (the status line says so), so two kick sources on the
//   board are never a silent guess. "" (the default): the rule above.
// - The source followed when the song was saved (setKept, saved as linkKept) is waited for at load as the one followed,
//   up to `patience` reads, so a project with two kick sources opens on the same one whatever loads first.
// - The audio thread reads through a Session (one per block), a LinkKicks for the engine: the open map is handed over
//   through an atomic pointer, the audio thread marks the one it reads (a hazard), and a map no longer followed is freed
//   only once the audio thread is not in it. No lock, no allocation, no wait.
// - connected(): a map is followed and its writer's heartbeat is less than two seconds old.
//
// No JUCE. Shared through wuja (link/KickMapReader.*, EVICT's reader): the same file in SHIV, FELONY, SCRAM, EVICT and
// LOCKDOWN. Each says where it lives in KickMapPlace.h beside it: its namespace (this is <namespace>::link) and its kick
// types (<namespace>::LinkKicks and LinkKick). An EVICT in ROLE KICK is a source too (EVICT's stage E). The writers have
// the other side, KickMap.h, the same to the byte in MUGSHOT, WUJI, EVICT, LOCKDOWN, SHIV, FELONY and SCRAM.
namespace WUJA_KICKMAP_NAMESPACE::link
{
class KickMapReader
{
public:
    static constexpr int patience = 20;

    struct Source
    {
        std::string kind;              // "MUGSHOT" (kind=LIANGU on the board) or "WUJI"
        std::string map, track, host;
        std::uint32_t pid = 0;
        bool sameProcess = false, sameHost = false;
        bool followed = false;         // the one followed now (sources() only)
        std::string name() const { return track.empty() ? kind : track; }
        // "WUJI · KICK": the kind and the track (the track alone when it already starts with the kind: "WUJI 3F2A")
        std::string label() const;
        // How a pick names it across sessions: the kind and the track ("WUJI|KICK")
        std::string key() const { return kind + "|" + track; }
    };

    KickMapReader() = default;
    ~KickMapReader();

    // Message thread
    void update();
    void update (const std::vector<wujiaudio::linkboard::Entry>&);   // the board's entries as read
    std::vector<Source> sources() const;
    std::string following() const;          // the followed source's label ("" none)
    std::string followedKey() const;        // its key ("" none): what the song keeps as linkKept
    void setHostName (const std::string& h) { host = h; }

    // The pick by name: "" the nearest (the rule), else a source's key
    void setChoice (const std::string& key);
    const std::string& choice() const noexcept { return chosen; }
    bool choiceMissing() const;              // a source picked and none of it on the board
    // The source followed when the song was saved: waited for as the one followed, up to `patience` reads
    void setKept (const std::string& key);

    // The kick sources a board shows (static for the tests)
    static std::vector<Source> collect (const std::vector<wujiaudio::linkboard::Entry>&, std::uint32_t thisProcess,
                                        const std::string& thisHost);
    // A key's label ("WUJI|KICK": "WUJI · KICK")
    static std::string labelOf (const std::string& key);

    // The audio thread's view of the map followed, for one block
    class Session final : public WUJA_KICKMAP_NAMESPACE::LinkKicks
    {
    public:
        explicit Session (const KickMapReader&) noexcept;
        ~Session() override;
        bool connected() const noexcept override;
        int kicks (double from, double to, WUJA_KICKMAP_NAMESPACE::LinkKick* out, int max) const noexcept override;

        Session (const Session&) = delete;
        Session& operator= (const Session&) = delete;

    private:
        const KickMapReader& reader;
        const wujiaudio::kickmap::View* view = nullptr;
    };

private:
    void follow (const Source*);

    std::string host, chosen, pendingKey;
    mutable std::mutex lock;                 // the message side's lists
    std::vector<Source> found;
    std::string followedMap, followedLabel, followedKeyNow;
    int missing = 0;
    std::unique_ptr<wujiaudio::kickmap::View> open;               // the map followed
    std::vector<std::unique_ptr<wujiaudio::kickmap::View>> retired;   // freed once the audio thread is out of them
    std::atomic<const wujiaudio::kickmap::View*> live { nullptr };
    mutable std::atomic<const wujiaudio::kickmap::View*> hazard { nullptr };
};
}
