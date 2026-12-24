// SPDX-License-Identifier: GPL-3.0-or-later
//
// coop_mod_share.h: the network thread keeps what came; the present thread
// sends, compares and hands the host's values to the loader.
#include "coop_mod_share.h"

#include "coop_gold_mode.h"
#include "coop_hv_mode.h"
#include "coop_race_mode.h"
#include "coop_pause_world_mode.h"
#include "coop_pickup_share.h"
#include "coop_switch_stand_mode.h"

#include <array>
#include <map>
#include <mutex>
#include <utility>
#include <variant>

#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/protocol/mod_world.hpp"
#include "coop/protocol/race.hpp"

namespace CoopModShare {

namespace {

namespace proto = coop::protocol;

std::string Short(const proto::ModEntry& e) {
    return e.version.empty() ? e.id : e.id + " " + e.version;
}

struct Glue {
    std::mutex mutex;
    Provider provider;
    bool provider_expected = false;  // ExpectProvider until SetProvider
    bool connected = false;
    bool hosting = false;
    std::uint8_t host_number = 0;
    std::map<std::uint8_t, proto::ModList> lists;  // the others', by number
    std::map<std::uint8_t, std::string> names;
    std::optional<proto::ModList> list_sent;  // on this connection
    std::optional<std::vector<proto::ModSetting>> shared_sent;
    bool host_values_due = false;  // the present thread hands host_values on
    std::optional<std::vector<proto::ModSetting>> host_values;
    std::vector<std::string> differences;     // as last told
    std::map<std::uint8_t, std::size_t> guests_told;  // host: differences last told per guest
    std::map<std::uint8_t, int> seedless;  // a player's seed against the host's, as last told: 0 same, 1 none, 2 other files (#59)
    std::optional<proto::JoinWorld> refusal;  // seed gate: the last REFUSED wrong_world's world, until taken
    std::optional<ModsRefusal> mods_refusal;  // mods gate: the host's list at a REFUSED mods_differ, until taken
    std::vector<std::string> lines;
    void Line(std::string text) {
        if (lines.size() < 32) {
            lines.push_back(std::move(text));
        }
    }
    void Reset() {
        connected = false;
        hosting = false;
        host_number = 0;
        lists.clear();
        names.clear();
        list_sent.reset();
        shared_sent.reset();
        host_values.reset();
        host_values_due = true;
        differences.clear();
        guests_told.clear();
        seedless.clear();
    }
};

Glue& TheGlue() {
    static Glue glue;
    return glue;
}

}  // namespace

proto::ModList WithLooks(proto::ModList mine, const proto::ModList& looks, const proto::ModList& host) {
    const auto has = [](const proto::ModList& list, const std::string& id) {
        for (const proto::ModEntry& e : list.mods) {
            if (e.id == id) return true;
        }
        return false;
    };
    for (const proto::ModEntry& e : looks.mods) {
        if (mine.mods.size() >= proto::kMaxModEntries) break;
        if (has(mine, e.id)) continue;
        for (const proto::ModEntry& h : host.mods) {
            if (h.id != e.id) continue;
            mine.mods.push_back(e);
            // Hashed another way than the host's (a Link model: kHashWayModels): sent as not known, which is no
            // difference. A public server before 0.15.2 takes "the host's kit is older" for a list that is not the
            // host's, and kicks a player whose list grows to it ("changed its mods mid-game").
            if (proto::hash_way(h.hash) != proto::hash_way(e.hash)) mine.mods.back().hash = {};
            break;
        }
    }
    return mine;
}

void FitSettings(std::vector<proto::ModSetting>& settings) {
    // Whole entries only, never a cut value (a cut settings string is another world). The randomizer's entries are
    // counted first, for both limits (bytes and kMaxModSettingEntries), so other mods' entries can never push the host's
    // OOTRR settings string or seed out (the guest would build its own settings: another world); they always fit
    // (30000 + a seed and a few words < 48 KiB, a handful of entries). Co-op's own values lead the rest (the caller
    // puts them first), so they come next.
    std::vector<bool> keep(settings.size(), false);
    std::size_t bytes = 0;
    std::size_t count = 0;
    for (const bool rando : {true, false}) {
        for (std::size_t i = 0; i < settings.size() && count < proto::kMaxModSettingEntries; ++i) {
            const proto::ModSetting& s = settings[i];
            if ((s.mod_id == proto::kRandoModId) != rando || s.value.size() > proto::kMaxModSettingValueChars ||
                bytes + s.value.size() > proto::kMaxModSettingValuesBytes) {
                continue;
            }
            bytes += s.value.size();
            ++count;
            keep[i] = true;
        }
    }
    std::vector<proto::ModSetting> kept;
    for (std::size_t i = 0; i < settings.size(); ++i) {
        if (keep[i]) kept.push_back(std::move(settings[i]));
    }
    settings = std::move(kept);
}

std::vector<std::string> Compare(const proto::ModList& host, const proto::ModList& mine, std::size_t max) {
    std::vector<std::string> out;
    std::size_t more = 0;
    const auto add = [&](std::string line) {
        if (out.size() < max) {
            out.push_back(std::move(line));
        } else {
            ++more;
        }
    };
    // The rule is coop/protocol/mod_world.hpp's mod_diffs (the server's Heroes vs Villains preflight uses it too).
    using Kind = proto::ModDiffKind;
    for (const proto::ModDiff& d : proto::mod_diffs(host, mine)) {
        switch (d.kind) {
        case Kind::missing:
            add("missing " + Short(*d.host) + " (the host has it)");
            break;
        case Kind::version:
            add(d.host->id + ": you have " + (d.mine->version.empty() ? "no version" : d.mine->version) + ", the host " +
                (d.host->version.empty() ? "no version" : d.host->version));
            break;
        case Kind::files:
            add(Short(*d.host) + ": your files differ from the host's");
            break;
        case Kind::host_kit_older:
            add("the host's kit is older than yours: its mod files can't be checked against yours (the host updates)");
            break;
        case Kind::own_kit_older:
            add("your kit is older than the host's: your mod files can't be checked against its (update to its kit)");
            break;
        case Kind::extra:
            add("extra " + Short(*d.mine) + " (the host does not have it)");
            break;
        }
    }
    if (more > 0) {
        out.push_back("and " + std::to_string(more) + " more");
    }
    return out;
}

// The seed checks are coop/protocol/mod_world.hpp's (row 281: the server holds a player out of the world by the same
// rule).
void MarkHashWay(proto::ModHash& hash) { proto::mark_hash_way(hash); }
std::uint8_t HashWay(const proto::ModHash& hash) { return proto::hash_way(hash); }
bool IsSeedId(std::string_view id) { return proto::is_seed_id(id); }
std::string SeedMissing(const proto::ModList& host, const proto::ModList& theirs) {
    return proto::seed_missing(host, theirs);
}
std::string SeedFilesOther(const proto::ModList& host, const proto::ModList& theirs) {
    return proto::seed_files_other(host, theirs);
}
int SeedKitOther(const proto::ModList& host, const proto::ModList& theirs, std::string* seed) {
    return proto::seed_kit_other(host, theirs, seed);
}

namespace {
std::string Who(std::uint8_t number, std::string_view name) {
    return "player " + std::to_string(number) + (name.empty() ? std::string() : " (" + std::string(name) + ")");
}
}  // namespace

std::string SeedlessLine(std::uint8_t number, std::string_view name, std::string_view seed) {
    return "Mods: " + Who(number, name) + " runs WITHOUT the randomizer seed " + std::string(seed) +
           ": the base game (other items in chests), another world than the host's";
}

std::string SeedExtraLine(std::uint8_t number, std::string_view name, std::string_view seed) {
    return "Mods: " + Who(number, name) + " plays the randomizer seed " + std::string(seed) +
           ", not the host's: another world";
}

std::string RandoSettingsName(const std::optional<std::vector<proto::ModSetting>>& host_values) {
    return host_values ? proto::rando_settings_name(*host_values) : std::string();   // (one home: mod_world)
}


std::string SeedlessMineLine(std::string_view seed) {
    return "Mods: you run WITHOUT the host's randomizer seed " + std::string(seed) +
           ": your game is the base game, not the host's world, until the seed is built and the game started again "
           "(the Randomizer's lines say why)";
}

std::string SeedOtherLine(std::uint8_t number, std::string_view name, std::string_view seed) {
    return "Mods: " + Who(number, name) + " has the randomizer seed " + std::string(seed) +
           " built unlike the host's: on another kit (another OOTRR) it is another world (other items in chests); "
           "all need the same kit";
}

std::string SeedOtherMineLine(std::string_view seed) {
    return "Mods: your randomizer seed " + std::string(seed) +
           " is built unlike the host's: on another kit (another OOTRR) it is another world (other items in chests); "
           "update to the host's kit";
}

std::string SeedKitLine(std::uint8_t number, std::string_view name, std::string_view seed, bool newer) {
    return "Mods: " + Who(number, name) + " is on " + (newer ? "a newer" : "an older") +
           " kit than the host's, so its randomizer seed " + std::string(seed) +
           " can't be checked (it may be another world); " +
           (newer ? "the host updates to it" : "it updates to the host's kit");
}

std::string SeedKitMineLine(std::string_view seed, bool newer) {
    return newer ? "Mods: the host's kit is older than yours, so its randomizer seed " + std::string(seed) +
                       " can't be checked against yours (it may be another world): the host updates to your kit"
                 : "Mods: your kit is older than the host's, so your randomizer seed " + std::string(seed) +
                       " can't be checked against its (it may be another world): update to the host's kit";
}

std::string SeedBackLine(std::uint8_t number, std::string_view name) {
    return "Mods: " + Who(number, name) + " runs the host's randomizer seed now";
}

std::optional<std::vector<proto::ModEntry>> HelloSeeds() {
    Provider p;
    bool expected = false;
    {
        Glue& g = TheGlue();
        std::lock_guard lock(g.mutex);
        p = g.provider;
        expected = g.provider_expected;
    }
    if (!p.mine) {
        if (expected) return std::nullopt;  // (the mod loader starts after co-op: its seeds are not known yet)
        return std::vector<proto::ModEntry>{};  // (no mod loader: the base game)
    }
    if (p.hashed && !p.hashed()) return std::nullopt;   // (asked first: true, then `mine` is final)
    const std::optional<proto::ModList> mine = p.mine();
    return mine ? proto::seed_entries(*mine) : std::vector<proto::ModEntry>{};
}

std::optional<proto::JoinWorld> TakeRefusal() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return std::exchange(g.refusal, std::nullopt);
}

std::optional<ModsRefusal> TakeModsRefusal() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return std::exchange(g.mods_refusal, std::nullopt);
}

void SetProvider(Provider provider) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    g.provider = std::move(provider);
    g.provider_expected = false;
}

void ExpectProvider() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    if (!g.provider.mine) g.provider_expected = true;
}

void OnEvent(const coop::net::Event& event, coop::net::Client& client) {
    using coop::net::EventKind;
    // fix-slow-handler-event5-0152: only its own messages take the lock. Frame holds it while it asks the mod loader,
    // whose lock is held for its file work (the mods folder read, its choices written).
    if (event.kind == EventKind::message && !std::holds_alternative<proto::ModList>(event.message) &&
        !std::holds_alternative<proto::ModSettings>(event.message)) {
        return;
    }
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    switch (event.kind) {
    case EventKind::welcomed:
    case EventKind::reconnected:
    case EventKind::disconnected:
        if (event.kind == EventKind::disconnected) {
            CoopPauseWorldMode::OnLeft();  // (a game alone pauses as in solo)
            CoopHvMode::OnLeft();
            CoopRaceMode::OnLeft();   // (audit-solo-works-0152: no race once alone: Trial of Courage starts solo)
        }
        g.Reset();  // each connection starts with nothing; the server gives the rest
        g.connected = event.kind != EventKind::disconnected;
        g.hosting = g.connected && client.is_host();
        if (event.kind == EventKind::welcomed) {
            // A new session: Shared until its host says (a rejoin keeps it). The first player in is the host
            // from here and gets no host change: its own choice is in force now.
            CoopGoldMode::OnWelcomed(g.hosting);  // (coop_hook.cpp logs the mode)
            CoopRaceMode::OnWelcomed(g.hosting);
            CoopSwitchStandMode::OnWelcomed(g.hosting);
            CoopPickupShare::OnWelcomed(g.hosting);
            CoopPauseWorldMode::OnWelcomed(g.hosting);
            CoopHvMode::OnWelcomed(g.hosting);
        } else if (event.kind == EventKind::reconnected) {
            // A rejoin: the disconnect's OnLeft left Heroes vs Villains outside a session, and the server's admit sends
            // its HV_SETUP (a started setup) and the host's MOD_SETTINGS again; without this both were dropped.
            CoopRaceMode::OnRejoined();
            CoopHvMode::OnWelcomed(g.hosting, true);
        }
        g.host_number = client.host_number();
        for (const auto& p : client.players()) {
            g.names[p.number] = p.nickname;
        }
        return;
    case EventKind::host_changed:
        g.hosting = client.is_host();
        g.host_number = client.host_number();
        g.shared_sent.reset();  // a new host sends its own values
        if (g.hosting) {
            g.host_values.reset();
            g.host_values_due = true;
            CoopGoldMode::OnHosting();  // our choice, unless a host before us told the session's mode
            CoopRaceMode::OnHosting();
            CoopSwitchStandMode::OnHosting();
            CoopPickupShare::OnHosting();
            CoopPauseWorldMode::OnHosting();
            CoopHvMode::OnHosting();
        }
        g.differences.clear();
        g.guests_told.clear();
        g.seedless.clear();
        return;
    case EventKind::player_joined:
    case EventKind::player_renamed:
        g.names[event.player] = event.nickname;
        return;
    case EventKind::refused:
        if (event.world) g.refusal = event.world;  // seed gate: the menu offers to play the host's seed
        if (event.refuse_reason == proto::RefuseReason::mods_differ) {   // (mods gate: matched at the title)
            if (const auto host = g.lists.find(g.host_number); host != g.lists.end()) {
                const auto name = g.names.find(g.host_number);
                g.mods_refusal = ModsRefusal{host->second, name != g.names.end() ? name->second : std::string()};
            }
        }
        // Taken out of a session (REFUSED after WELCOME): out from here. The leave that follows (coop_hook.cpp Run's
        // end) resets the rest; while this still said connected, coop_mods_runtime MatchTick dropped the refusal.
        g.connected = false;
        return;
    case EventKind::player_left:
        g.lists.erase(event.player);
        g.names.erase(event.player);
        g.guests_told.erase(event.player);
        g.seedless.erase(event.player);
        return;
    case EventKind::message:
        break;
    default:
        return;
    }
    if (const auto* list = std::get_if<proto::ModList>(&event.message)) {
        g.lists[list->player_number] = *list;
    } else if (const auto* settings = std::get_if<proto::ModSettings>(&event.message)) {
        if (!g.hosting) {
            g.host_values = settings->settings;
            g.host_values_due = true;
            CoopGoldMode::OnHostSettings(settings->settings);
            CoopRaceMode::OnHostSettings(settings->settings);
            CoopSwitchStandMode::OnHostSettings(settings->settings);
            CoopPickupShare::OnHostSettings(settings->settings);
            CoopPauseWorldMode::OnHostSettings(settings->settings);
            CoopHvMode::OnHostSettings(settings->settings);
        }
    }
}

void Frame(coop::host::Session* session) {
    Glue& g = TheGlue();
    std::optional<proto::Message> send_list;
    std::optional<proto::Message> send_settings;
    std::string race_in_settings;   // the race id send_settings carries (CoopGoldMode::MarkRaceSent once sent)
    std::optional<std::optional<std::vector<proto::ModSetting>>> hand_on;
    std::function<void(std::optional<std::vector<proto::ModSetting>>)> host_values;
    {
        std::lock_guard lock(g.mutex);
        if (g.host_values_due && g.provider.host_values) {
            g.host_values_due = false;
            hand_on = g.host_values;
            host_values = g.provider.host_values;
        }
        if (session != nullptr && g.connected) {
            const bool hashed = !g.provider.hashed || g.provider.hashed();  // (asked first: true, then `mine` is final)
            std::optional<proto::ModList> mine = g.provider.mine ? g.provider.mine() : std::nullopt;
            if (mine && !g.hosting && g.provider.look) {
                if (const auto host = g.lists.find(g.host_number); host != g.lists.end()) {
                    if (const auto looks = g.provider.look()) mine = WithLooks(std::move(*mine), *looks, host->second);
                }
            }
            if (mine && g.list_sent != mine) {
                g.list_sent = mine;
                send_list = *mine;
            }
            if (g.hosting) {
                // Co-op's own host settings first (CoopGoldMode: the mode in force and, Not shared, the race id;
                // never cut off below), then the mods'. A mod that calls itself "coop" cannot give the same keys.
                std::vector<proto::ModSetting> shared{CoopGoldMode::AsSetting(CoopGoldMode::InForce()),
                                                      CoopRaceMode::AsSetting(), CoopSwitchStandMode::AsSetting(),
                                                      CoopPauseWorldMode::AsSetting(), CoopPickupShare::AsSetting()};
                for (proto::ModSetting& s : CoopHvMode::AsSettings()) shared.push_back(std::move(s));
                if (auto race = CoopGoldMode::RaceSetting()) {
                    race_in_settings = race->value;
                    shared.push_back(std::move(*race));
                }
                // design-join-host-items-0143: the game id in every mode (the save waits for it: GameIdSendDue).
                if (auto game = CoopGoldMode::GameSetting()) {
                    race_in_settings = game->value;
                    shared.push_back(std::move(*game));
                }
                if (auto takes = CoopGoldMode::GroupSaveSetting()) shared.push_back(std::move(*takes));
                if (g.provider.shared) {
                    for (proto::ModSetting& s : g.provider.shared()) {
                        if (s.mod_id != CoopGoldMode::kModId ||
                            (s.key != CoopGoldMode::kKey && s.key != CoopGoldMode::kRaceKey &&
                             s.key != CoopGoldMode::kGameKey && s.key != CoopGoldMode::kGroupSaveKey &&
                             s.key != proto::kRaceKey && s.key != CoopSwitchStandMode::kKey &&
                             s.key != CoopPauseWorldMode::kKey && s.key != CoopPickupShare::kKey &&
                             !CoopHvMode::OwnKey(s))) {
                            shared.push_back(std::move(s));
                        }
                    }
                }
                FitSettings(shared);   // (at most kMaxModSettingEntries, the randomizer's kept first)
                if (g.shared_sent != shared) {
                    g.shared_sent = shared;
                    send_settings = proto::ModSettings{proto::kPlayerSelf, std::move(shared)};
                } else if (!race_in_settings.empty()) {
                    CoopGoldMode::MarkRaceSent(race_in_settings);   // (sent before)
                }
            }
            if (mine && hashed && !g.hosting) {
                const auto host = g.lists.find(g.host_number);
                if (host != g.lists.end()) {
                    std::vector<std::string> diff = Compare(host->second, *mine);
                    if (diff != g.differences) {
                        if (const std::string seed = SeedMissing(host->second, *mine); !seed.empty()) {
                            g.Line(SeedlessMineLine(seed));  // (the other differences are in the Mods tab)
                        } else if (const std::string other = SeedFilesOther(host->second, *mine); !other.empty()) {
                            g.Line(SeedOtherMineLine(other));
                        } else if (std::string kit_seed; const int kit = SeedKitOther(host->second, *mine, &kit_seed)) {
                            g.Line(SeedKitMineLine(kit_seed, kit > 0));
                        } else if (!diff.empty()) {
                            g.Line("Mods: yours differ from the host's (" + diff.front() +
                                   (diff.size() > 1 ? ", ..." : "") + "): see the Mods tab");
                        } else if (!g.differences.empty()) {
                            g.Line("Mods: yours now match the host's");
                        }
                        g.differences = std::move(diff);
                    }
                }
            }
            // A player without the host's seed plays another world (#59): the host and every other player are told,
            // once per change (a guest compares the others' lists with the host's).
            const proto::ModList* host_list = nullptr;
            if (g.hosting && mine) {
                host_list = &*mine;
            } else if (!g.hosting) {
                const auto host = g.lists.find(g.host_number);
                if (host != g.lists.end()) host_list = &host->second;
            }
            if (host_list != nullptr) {
                for (const auto& [number, list] : g.lists) {
                    if (!g.hosting && number == g.host_number) continue;
                    // 0: the host's seed, 1: none (SeedMissing), 2: other files (SeedFilesOther: another kit),
                    // 3 / 4: hashed another way (SeedKitOther: the player's kit is older / newer than the host's)
                    std::string seed = SeedMissing(*host_list, list);
                    int state = seed.empty() ? 0 : 1;
                    if (state == 0) {
                        seed = SeedFilesOther(*host_list, list);
                        if (!seed.empty()) state = 2;
                    }
                    if (state == 0) {
                        if (const int kit = SeedKitOther(*host_list, list, &seed)) state = kit > 0 ? 4 : 3;
                    }
                    if (state == 0) {
                        seed = proto::seed_extra(*host_list, list);
                        if (!seed.empty()) state = 5;  // a seed the host does not play
                    }
                    const auto told = g.seedless.try_emplace(number, 0).first;
                    if (told->second == state) continue;
                    told->second = state;
                    const auto name = g.names.find(number);
                    const std::string who = name != g.names.end() ? name->second : std::string();
                    g.Line(state == 1   ? SeedlessLine(number, who, seed)
                           : state == 2 ? SeedOtherLine(number, who, seed)
                           : state == 5 ? SeedExtraLine(number, who, seed)
                           : state >= 3 ? SeedKitLine(number, who, seed, state == 4)
                                        : SeedBackLine(number, who));
                }
            }
            if (mine && hashed && g.hosting) {
                for (const auto& [number, list] : g.lists) {
                    const std::size_t n = Compare(*mine, list, 1000).size();
                    const auto told = g.guests_told.find(number);
                    if (told == g.guests_told.end() || told->second != n) {
                        g.guests_told[number] = n;
                        if (n > 0) {
                            const auto name = g.names.find(number);
                            g.Line("Mods: player " + std::to_string(number) +
                                   (name != g.names.end() ? " (" + name->second + ")" : "") + " has " +
                                   std::to_string(n) + (n == 1 ? " mod" : " mods") + " unlike yours");
                        }
                    }
                }
            }
        }
    }
    if (hand_on && host_values) {
        host_values(*hand_on);
    }
    for (auto* m : {&send_list, &send_settings}) {
        if (!*m) {
            continue;
        }
        const bool sent = session->with_client([&](coop::net::Client& client) {
            return client.state() == coop::net::State::connected && client.send(**m);
        });
        if (sent && m == &send_settings && !race_in_settings.empty()) {
            CoopGoldMode::MarkRaceSent(race_in_settings);
        }
        if (!sent) {
            std::lock_guard lock(g.mutex);
            if (m == &send_list) {
                g.list_sent.reset();  // the next frame tries again
            } else {
                g.shared_sent.reset();
            }
        }
    }
}

std::vector<std::string> TakeLines() {
    Glue& g = TheGlue();
    std::function<std::vector<std::string>()> notes;
    std::vector<std::string> out;
    {
        std::lock_guard lock(g.mutex);
        out = std::exchange(g.lines, {});
        notes = g.provider.notes;
    }
    if (notes) {
        for (std::string& line : notes()) out.push_back(std::move(line));  // outside our lock: the mods lock their own
    }
    return out;
}

View Now() {
    Glue& g = TheGlue();
    View v;
    decltype(g.provider.mine) mine_of;
    {
        std::lock_guard lock(g.mutex);
        mine_of = g.provider.mine;
    }
    if (mine_of) {   // (called without the lock: the provider reads the game's own list)
        if (const std::optional<proto::ModList> mine = mine_of()) {
            v.mods = mine->mods.size();
            for (const auto& e : mine->mods) {
                if (proto::is_seed_id(e.id)) v.seed = proto::seed_word_of(e.id);
            }
        }
    }
    std::lock_guard lock(g.mutex);
    v.connected = g.connected;
    v.hosting = g.hosting;
    v.host_list_known = g.hosting || g.lists.count(g.host_number) != 0;
    v.differences = g.differences;
    if (g.connected && !g.hosting) {
        if (const auto host = g.lists.find(g.host_number); host != g.lists.end()) v.host_list = host->second;
        if (const auto name = g.names.find(g.host_number); name != g.names.end()) v.host_name = name->second;
    }
    for (const auto& [number, n] : g.guests_told) {
        if (n > 0) {
            const auto name = g.names.find(number);
            v.guests_differ.push_back("Player " + std::to_string(number) +
                                      (name != g.names.end() ? " (" + name->second + ")" : "") + ": " +
                                      std::to_string(n) + (n == 1 ? " mod differs" : " mods differ"));
        }
    }
    return v;
}

}  // namespace CoopModShare
