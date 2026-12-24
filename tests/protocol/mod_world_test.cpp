// SPDX-License-Identifier: GPL-3.0-or-later
// Row 281: the one check of a player's randomizer seed against the host's (coop/protocol/mod_world.hpp).
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/mod_world.hpp"

namespace proto = coop::protocol;

namespace {
proto::ModEntry entry(const char* id, std::uint8_t hash = 0, bool way2 = false) {
  proto::ModEntry e{id, "", {}};
  e.hash[0] = hash;
  if (way2) proto::mark_hash_way(e.hash);
  return e;
}
}  // namespace

TEST_CASE("mod world: a seed id and its word") {
  CHECK(proto::is_seed_id("randomizer-n2bteykm"));
  CHECK(proto::is_seed_id("randomizer-n2bteykm-keysanity"));
  CHECK_FALSE(proto::is_seed_id("randomizer-"));
  CHECK_FALSE(proto::is_seed_id("oot-remake-randomizer"));
  CHECK_FALSE(proto::is_seed_id("randomizer-N2BTEYKM"));
  CHECK(proto::seed_word_of("randomizer-n2bteykm-keysanity") == "N2BTEYKM-KEYSANITY");
}

TEST_CASE("mod world: what differs from the host's seed, in order, and the host's own list is the same world") {
  const proto::ModList host{1, {entry("hud", 7), entry("randomizer-abc", 5)}};
  CHECK(proto::world_of(host, host).diff == proto::WorldDiff::same);
  CHECK_FALSE(proto::world_held(host, host));
  // Other mods never hold a player (they are only told): a missing hud is the same world.
  CHECK_FALSE(proto::world_held(host, proto::ModList{2, {entry("randomizer-abc", 5)}}));
  // The base game (vanilla, or the seed not built yet).
  auto w = proto::world_of(host, proto::ModList{2, {entry("hud", 7)}});
  CHECK(w.diff == proto::WorldDiff::missing);
  CHECK(w.seed == "ABC");
  // Another seed: the host's is missing first.
  w = proto::world_of(host, proto::ModList{2, {entry("randomizer-xyz", 5)}});
  CHECK(w.diff == proto::WorldDiff::missing);
  CHECK(w.seed == "ABC");
  // The same seed word, other files (another OOTRR), both hashed the same way.
  w = proto::world_of(host, proto::ModList{2, {entry("randomizer-abc", 6)}});
  CHECK(w.diff == proto::WorldDiff::other_files);
  CHECK(w.seed == "ABC");
  // A hash not known yet is not compared.
  CHECK_FALSE(proto::world_held(host, proto::ModList{2, {entry("randomizer-abc", 0)}}));
  // Hashed another way (an older kit): can't be checked, not held (the games say so).
  CHECK_FALSE(proto::world_held(host, proto::ModList{2, {entry("randomizer-abc", 6, true)}}));
  std::string seed;
  CHECK(proto::seed_kit_other(host, proto::ModList{2, {entry("randomizer-abc", 6, true)}}, &seed) == 1);
  CHECK(seed == "ABC");
  // The host plays the base game, the player a seed.
  w = proto::world_of(proto::ModList{1, {entry("hud", 7)}}, proto::ModList{2, {entry("randomizer-xyz", 1)}});
  CHECK(w.diff == proto::WorldDiff::extra);
  CHECK(w.seed == "XYZ");
  // Neither plays a seed.
  CHECK_FALSE(proto::world_held(proto::ModList{1, {}}, proto::ModList{2, {entry("hud", 7)}}));
}

TEST_CASE("mod world: the hash way mark") {
  proto::ModHash h{};
  CHECK(proto::hash_way(h) == 1);
  proto::mark_hash_way(h);
  CHECK(proto::hash_way(h) == proto::kHashWay);
}

TEST_CASE("mod world: the host's settings name and the room list's tag (one home with coop_mod_share's lines)") {
  using S = proto::ModSetting;
  CHECK(proto::rando_settings_name({}).empty());
  CHECK(proto::rando_settings_name({S{"hud", "preset", "x"}}).empty());   // (no randomizer value: not known)
  CHECK(proto::rando_settings_name({S{proto::kRandoModId, "on", "1"}}) == "default");
  CHECK(proto::rando_settings_name({S{proto::kRandoModId, "preset", "keysanity"}}) == "keysanity");
  CHECK(proto::rando_settings_name({S{proto::kRandoModId, "settings", " OOTRR1-ABCDEFGHIJKLMNOPQRSTU"}}) ==
        "settings string OOTRR1-ABCDEFGHIJKLM...");

  const proto::ModList base{1, {entry("hud", 7)}};
  const proto::ModList rando{1, {entry("hud", 7), entry("randomizer-n2bteykm", 5)}};
  const std::vector<S> keys{S{proto::kRandoModId, "preset", "keysanity"}};
  CHECK(proto::world_tag(base, &keys).empty());   // (the base game: no tag)
  CHECK(proto::world_tag(rando, nullptr) == "Randomizer N2BTEYKM");
  CHECK(proto::world_tag(rando, &keys) == "Randomizer N2BTEYKM (keysanity)");
  // Never more than kMaxWorldTagBytes, printable ASCII only (the relay passes nothing else on).
  const std::vector<S> odd{S{proto::kRandoModId, "preset", std::string(60, 'k') + "\x01\xc3\xa9"}};
  const std::string tag = proto::world_tag(rando, &odd);
  CHECK(tag.size() == proto::kMaxWorldTagBytes);
  CHECK(tag.rfind("Randomizer N2BTEYKM (kkk", 0) == 0);
  CHECK(tag.substr(tag.size() - 4) == "...)");
  const std::vector<S> bad{S{proto::kRandoModId, "preset", "a\x01\xc3"}};
  CHECK(proto::world_tag(rando, &bad) == "Randomizer N2BTEYKM (a?" "?)");
  for (const char c : tag) CHECK((c >= 0x20 && c <= 0x7E));
}

namespace {
using namespace coop::protocol;
TEST_CASE("enemy gate: join_check takes only the host's two hashes, after the seeds") {
  ModEntry abc{"randomizer-abc", "", {}};
  abc.hash[0] = 5;
  const ModList seeded{1, {abc}};
  const ModList base{1, {}};
  EnemyFiles host;
  host.built.fill(1);
  host.extra.fill(2);
  host.bits = EnemyFiles::kExtra;
  EnemyFiles built = host, extra = host, bits = host;
  built.built[31] = 9;
  extra.extra[31] = 9;
  bits.bits |= EnemyFiles::kEnhanced;
  for (const bool seed : {false, true}) {
    CAPTURE(seed);
    const ModList& list = seed ? seeded : base;
    const std::vector<ModEntry> mine = seed ? std::vector<ModEntry>{abc} : std::vector<ModEntry>{};
    CHECK(join_check(&list, mine, std::nullopt, std::nullopt).gate == JoinGate::ok);
    CHECK(join_check(&list, mine, host, host).gate == JoinGate::ok);
    CHECK(join_check(&list, mine, host, bits).gate == JoinGate::ok);   // (the hashes decide)
    for (const std::optional<EnemyFiles>& other :
         {std::optional<EnemyFiles>(), std::optional(built), std::optional(extra)}) {
      const JoinCheck c = join_check(&list, mine, host, other);
      CHECK(c.gate == JoinGate::refuse);
      CHECK(c.mismatch == WorldMismatch::enemies);
      CHECK(c.seed.empty());
      CHECK(join_check(&list, mine, other, host).mismatch == WorldMismatch::enemies);   // (the other way round)
    }
  }
  // A seed that differs is said first, and a host not known yet is waited for.
  CHECK(join_check(&seeded, {}, host, std::nullopt).mismatch == WorldMismatch::missing);
  CHECK(join_check(nullptr, {}, host, std::nullopt).gate == JoinGate::wait);
}

// Seed gate (docs/seed-gate.md): the join check, the server's and the game's alike.
TEST_CASE("seed gate: join_check lets in only the host's seeds exactly, and waits for the host's hash") {
  ModEntry abc{"randomizer-abc", "1", {}};
  abc.hash[0] = 5;
  ModEntry abc_hello{"randomizer-abc", "", abc.hash};
  ModEntry other = abc_hello;
  other.hash[0] = 6;
  ModEntry xyz{"randomizer-xyz", "", {}};
  xyz.hash[0] = 7;
  const ModList seeded{1, {ModEntry{"hud", "2", {}}, abc}};
  const ModList base{1, {ModEntry{"hud", "2", {}}}};
  CHECK(join_check(&seeded, {abc_hello}).gate == JoinGate::ok);
  CHECK(join_check(&base, {}).gate == JoinGate::ok);
  const JoinCheck missing = join_check(&seeded, {});
  CHECK(missing.gate == JoinGate::refuse);
  CHECK(missing.mismatch == WorldMismatch::missing);
  CHECK(missing.seed == "ABC");
  CHECK(join_check(&seeded, {xyz}).mismatch == WorldMismatch::missing);
  CHECK(join_check(&seeded, {other}).mismatch == WorldMismatch::other_files);
  const JoinCheck extra = join_check(&seeded, {abc_hello, xyz});
  CHECK(extra.mismatch == WorldMismatch::extra);
  CHECK(extra.seed == "XYZ");
  CHECK(join_check(&base, {xyz}).mismatch == WorldMismatch::extra);
  // Another way of hashing (another kit) can't be checked: refused.
  ModEntry way1 = abc_hello;
  way1.hash = {};
  way1.hash[0] = 5;
  ModEntry way2 = way1;
  mark_hash_way(way2.hash);
  const ModList seeded2{1, {ModEntry{"randomizer-abc", "1", way2.hash}}};
  CHECK(join_check(&seeded2, {way1}).mismatch == WorldMismatch::other_files);
  // Not checked yet: no host list, or the host's seed not hashed.
  CHECK(join_check(nullptr, {}).gate == JoinGate::wait);
  const ModList unhashed{1, {ModEntry{"randomizer-abc", "1", {}}}};
  CHECK(join_check(&unhashed, {abc_hello}).gate == JoinGate::wait);
  // seed_entries: the seeds only, without versions, at most kMaxHelloSeeds.
  CHECK(seed_entries(seeded) == std::vector<ModEntry>{abc_hello});
}
}  // namespace

// design-hv-setup-menu-0144: mods_same is the game's Compare rule (a hash not known yet is no difference), and the
// server's Heroes vs Villains preflight built on it.
TEST_CASE("mod world: mods_same and the Heroes vs Villains preflight") {
  const proto::ModList host{0, {entry("a", 1, true), entry("b", 2, true)}};
  CHECK(proto::mods_same(host, host));
  CHECK(proto::mods_same(host, proto::ModList{0, {entry("b", 2, true), entry("a", 1, true)}}));  // order not compared
  CHECK(proto::mods_same(host, proto::ModList{0, {entry("a", 0), entry("b", 2, true)}}));  // not hashed yet
  CHECK_FALSE(proto::mods_same(host, proto::ModList{0, {entry("a", 1, true)}}));            // missing
  CHECK_FALSE(proto::mods_same(host, proto::ModList{0, {entry("a", 1, true), entry("b", 3, true)}}));  // files
  CHECK_FALSE(proto::mods_same(host, proto::ModList{0, {entry("a", 1, true), entry("b", 2), entry("c", 1)}}));
  CHECK_FALSE(proto::mods_same(host, proto::ModList{0, {entry("a", 1), entry("b", 2, true)}}));  // another kit
  REQUIRE(proto::mod_diffs(host, proto::ModList{0, {entry("a", 1), entry("b", 2)}}).size() == 1);  // one kit line

  proto::HvPlayerFacts h{1, true, proto::HvReady{proto::kHvReadySpirit | proto::kHvReadyKinds, 0}, &host, "0.15.0"};
  proto::HvPlayerFacts g{2, false, proto::HvReady{proto::kHvReadySpirit | proto::kHvReadyKinds, 0}, &host, "0.15.0"};
  CHECK(proto::hv_start_ok(proto::hv_preflight({h, g}, false, 1, 1), 0));
  CHECK_FALSE(proto::hv_start_ok(proto::hv_preflight({h, g}, true, 1, 1), 0));  // race
  CHECK(proto::hv_preflight({h, g}, false, 2, 0).session == proto::kHvSessionSides);
  CHECK(proto::hv_preflight({h}, false, 1, 0).session == proto::kHvSessionAlone);
  CHECK(proto::hv_start_ok(proto::hv_preflight({h}, false, 1, 0), proto::kHvSetupTestAlone));
  const proto::ModList early{0, {entry("a", 0), entry("b", 0)}};  // coop_mods_runtime's first list: zero hashes
  g.mods = &early;
  CHECK(proto::hv_player_checks(g, &host, "0.15.0") == proto::kHvCheckModsPending);  // never "differ"
  const proto::ModList more{0, {entry("a", 1, true), entry("b", 2, true), entry("c", 3, true)}};
  g.mods = &more;
  CHECK(proto::hv_player_checks(g, &host, "0.15.0") == proto::kHvCheckModsDiffer);
  g.mods = &host;
  g.release = "0.14.3";
  CHECK(proto::hv_player_checks(g, &host, "0.15.0") == proto::kHvCheckRelease);
  g.release.clear();
  CHECK(proto::hv_player_checks(g, &host, "0.15.0") == proto::kHvCheckRelease);  // not known
  g.release = "0.15.0";
  g.ready.reset();
  CHECK(proto::hv_player_checks(g, &host, "0.15.0") == proto::kHvCheckNoReady);
  g.ready = proto::HvReady{proto::kHvReadySpirit, 3};
  CHECK(proto::hv_player_checks(g, &host, "0.15.0") == proto::kHvCheckKinds);
  CHECK(proto::hv_first_bit(0x30) == 0x10);
  CHECK(proto::hv_check_line(proto::kHvCheckModsDiffer, "Mika", false) == "Mika: mods differ from yours (Mods tab says which)");
  CHECK(proto::hv_check_line(proto::kHvCheckModsDiffer, "Mika", true) == "Your mods differ: open the Mods tab");
  // Phase 3: a player's own lines and the session's lines are the setup checklist's rows: each fits a title row.
  for (std::uint16_t bit = 1; bit <= proto::kHvCheckAll; bit = static_cast<std::uint16_t>(bit << 1)) {
    CHECK(proto::hv_check_line(bit, "", true).size() <= 40);
  }
  for (std::uint8_t bit = 1; bit != 0 && bit <= proto::kHvSessionPlace; bit = static_cast<std::uint8_t>(bit << 1)) {
    CHECK(proto::hv_session_line(bit).size() <= 40);
  }
}

TEST_CASE("mod world: the setup's place (hv_place): read, written, kept by a preset, checked by the preflight") {
  using namespace coop::protocol;
  HvSettings s;
  CHECK(s.place.empty());
  bool listed = false;
  for (const ModSetting& e : hv_setting_entries(s)) listed = listed || e.key == "hv_place";
  CHECK(listed);  // (every key: the ini reads it by this list)
  s.on = true;
  for (const ModSetting& e : hv_wire_entries(s)) CHECK(e.key != "hv_place");  // the whole world: nothing sent
  s.place = "ShadowTemple";
  bool sent = false;
  for (const ModSetting& e : hv_wire_entries(s)) sent = sent || (e.key == "hv_place" && e.value == "ShadowTemple");
  CHECK(sent);
  CHECK(hv_settings_of(hv_wire_entries(s)).place == "ShadowTemple");
  CHECK(hv_preset(2, s).place == "ShadowTemple");
  CHECK(hv_preset_of(s) == 0);  // (a place is no rule: still Casual)
  HvPlayerFacts host;
  host.host = true;
  CHECK((hv_preflight({host}, false, 1, 0, "ShadowTemple").session & kHvSessionPlace) == 0);
  CHECK((hv_preflight({host}, false, 1, 0, "").session & kHvSessionPlace) == 0);
  CHECK((hv_preflight({host}, false, 1, 0, "Market_Child").session & kHvSessionPlace) != 0);
}


TEST_CASE("mod world: what a player does about each mod that differs (mod_fix_lines)") {
  const auto mod = [](const char* id, const char* version, std::uint8_t hash) {
    ModEntry e{id, version, {}};
    e.hash[0] = hash;
    return e;
  };
  const ModList host{1, {mod("chests", "1", 1), mod("hud", "2", 2), mod("tunic", "", 3), mod("same", "1", 4)}};
  const ModList mine{2, {mod("chests", "1\n", 1), mod("tunic", "", 9), mod("same", "1", 4), mod("grief", "3", 5)}};
  const std::vector<std::string> all = mod_fix_lines(host, mine, 10);
  REQUIRE(all.size() == 4);
  CHECK(all[0] == "chests: you have 1?, the host 1: get the host's");
  CHECK(all[1] == "hud 2: the host has it on: switch it on, or ask the host for its mod folder");
  CHECK(all[2] == "tunic: your files differ from the host's: ask the host for its mod folder");
  CHECK(all[3] == "grief 3: the host does not have it on: switch it off");
  CHECK(mod_fix_lines(host, mine, 2) == std::vector<std::string>{all[0], all[1], "and 2 more"});
  CHECK(mod_fix_lines(host, host, 10).empty());
}

TEST_CASE("mod world: match the host (design-mods-match-host-0144): what a guest switches, tells, and never touches") {
  using namespace coop::protocol;
  const ModList host{1, {entry("hud", 7, true), entry("chests", 3, true), entry("gone", 1, true),
                         entry("randomizer-abc", 5, true), entry(kRandoModId, 0)}};
  std::vector<InstalledMod> installed{{"hud", "", true},  {"chests", "", false}, {"extra", "", true},
                                      {"idle", "", false}, {"randomizer-xyz", "", true}};
  MatchPlan p = match_plan(host, installed, nullptr);
  CHECK(p.off == std::vector<std::string>{"extra"});    // on here, the host lacks it
  CHECK(p.on == std::vector<std::string>{"chests"});    // installed and off here, the host runs it
  REQUIRE(p.missing.size() == 1);
  CHECK(p.missing[0].id == "gone");                     // told, not switched
  CHECK(p.switches());
  // Seeds and the randomizer's control mod are the seed gate's: never switched, never missing.
  for (const auto& id : p.off) CHECK_FALSE(is_seed_id(id));
  // Another version: told, left as it is.
  installed[1] = {"chests", "2", false};
  p = match_plan(host, installed, nullptr);
  CHECK(p.on.empty());
  REQUIRE(p.other_version.size() == 1);
  CHECK(p.other_version[0].id == "chests");
  // Same version, other files (both hashed the same way): told only; a hash not known yet is no difference.
  installed[1] = {"chests", "", true};
  ModList mine{0, {entry("hud", 8, true), entry("chests", 0)}};
  p = match_plan(host, installed, &mine);
  REQUIRE(p.other_files.size() == 1);
  CHECK(p.other_files[0].id == "hud");
  // The host's own list against itself: nothing to do.
  std::vector<InstalledMod> same{{"hud", "", true}, {"chests", "", true}, {"gone", "", true}};
  CHECK(match_plan(host, same, &host).empty());
  // A host with no mods: every needed-alike mod on here goes off, off ones stay off.
  CHECK(match_plan(ModList{}, same, nullptr).off.size() == 3);
}

TEST_CASE("mod world: one mod under two folder names is one mod (design-mods-in-multiplayer-0152 phase 3)") {
  using namespace coop::protocol;
  const ModList host{1, {entry("big-swords", 7, true), entry("chests", 3, true)}};
  const ModList mine{2, {entry("chests", 3, true), entry("bigswords-v2", 7, true)}};
  CHECK(mod_diffs(host, mine).empty());
  CHECK(mods_same(host, mine));
  CHECK(mod_fix_lines(host, mine, 10).empty());
  std::vector<InstalledMod> installed{{"chests", "", true}, {"bigswords-v2", "", true}, {"idle", "", false}};
  CHECK(match_plan(host, installed, &mine).empty());
  // Switched off here for the next start: on again, by the id it has here.
  installed[1].on = false;
  MatchPlan p = match_plan(host, installed, &mine);
  CHECK(p.on == std::vector<std::string>{"bigswords-v2"});
  CHECK(p.missing.empty());
  installed[1].on = true;

  // Other files: still a mod missing and a mod more.
  const ModList other{2, {entry("chests", 3, true), entry("bigswords-v2", 8, true)}};
  const auto diffs = mod_diffs(host, other);
  REQUIRE(diffs.size() == 2);
  CHECK(diffs[0].kind == ModDiffKind::missing);
  CHECK(diffs[1].kind == ModDiffKind::extra);
  p = match_plan(host, installed, &other);
  CHECK(p.missing.size() == 1);
  CHECK(p.off == std::vector<std::string>{"bigswords-v2"});
  // Hashes not known, or made another way: no pair.
  CHECK(mod_diffs(ModList{1, {entry("a", 0)}}, ModList{2, {entry("b", 0)}}).size() == 2);
  CHECK(mod_diffs(ModList{1, {entry("a", 7, true)}}, ModList{2, {entry("b", 7)}}).size() == 2);
  CHECK(match_plan(host, installed, nullptr).off.size() == 1);
  // One mod stands for one mod: the second copy is still a mod more, and a mod with the host's id is never spent.
  CHECK(mod_diffs(ModList{1, {entry("a", 7, true)}}, ModList{2, {entry("b", 7, true), entry("c", 7, true)}}).size() == 1);
  CHECK(mod_diffs(ModList{1, {entry("a", 7, true), entry("b", 7, true)}}, ModList{2, {entry("b", 7, true)}}).size() == 1);
  // A seed goes by its id (the seed gate), never by its hash.
  CHECK(mod_diffs(ModList{1, {entry("randomizer-abc", 7, true)}}, ModList{2, {entry("my-seed", 7, true)}}).size() == 2);
}

TEST_CASE("mod world: a mod hashed by its kept Link model is not compared with an older game's hash of it") {
  using namespace coop::protocol;
  ModEntry kept = entry("tall-link", 5), older = entry("tall-link", 6);
  mark_hash_way(kept.hash, kHashWayModels);
  mark_hash_way(older.hash);
  CHECK(hash_way(kept.hash) == kHashWayModels);
  const auto diffs = mod_diffs(ModList{1, {older}}, ModList{2, {kept}});
  REQUIRE(diffs.size() == 1);
  CHECK(diffs[0].kind == ModDiffKind::host_kit_older);  // (told; no public game closes for it)
  CHECK(match_plan(ModList{1, {older}}, {{"tall-link", "", true}}, nullptr).empty());
}
