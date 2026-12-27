// SPDX-License-Identifier: GPL-3.0-or-later
// design-enhanced-enemies-squadala-side-0153 phase 1: the kit's list of this game's enemy files
// (lichii/hook/coop_enemy_set.h) and the cloned shots in it (coop_enemy_shots.cpp).
#include <doctest/doctest.h>

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "coop/protocol/spawn_guard.hpp"
#include "coop_enemy_base.h"
#include "coop_enemy_set.h"
#include "coop_enemy_shots.h"
#include "coop_objects_sync.h"
#include "coop_spawn.h"

namespace set = CoopEnemySet;
namespace es = CoopEnemyShots;
using es::Owner;
using es::Verdict;

namespace {
const std::string kBuilt(64, 'a');
const std::string kExtra = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789ABCDEF";
std::string File(const std::string& more, const std::string& extra = "-") {
    return "coop-enemies 1\nsource randomizer-1\nbuilt " + kBuilt + "\nextra " + extra + "\nbits 0\nskipped 0\n" + more;
}
// The set for one test, none after it.
struct Playing {
    explicit Playing(const std::string& more, const std::string& extra = "-") { set::Put(set::Parse(File(more, extra))); }
    ~Playing() { set::Put(std::nullopt); }
};
Verdict By(const char* shot, const char* shooter, Owner owner) {
    return es::Decide(shot, {1, 0, 0}, std::vector<es::Shooter>{{shooter, {0, 0, 0}, owner, 1}});
}
}  // namespace

TEST_CASE("enemy set: the kit's list") {
    const auto s = set::Parse("coop-enemies 1\r\nsource my seed\r\nbuilt " + kBuilt + "\r\nextra " + kExtra +
                              "\r\nbits 7\r\nskipped 2\r\nskip 010-a b.json\r\nskip 020-c.json\r\n"
                              "flag Squadala_FightPlayerCount\r\nlater word\r\n");
    REQUIRE(s);
    CHECK(s->source == "my seed");
    CHECK(set::HexOf(s->built) == kBuilt);
    CHECK(set::HexOf(s->extra, 8) == "0123456789abcdef");
    CHECK(s->extra[31] == 0xef);
    CHECK(s->bits == 7);
    CHECK(s->skipped == 2);
    CHECK(s->skipped_files == std::vector<std::string>{"010-a b.json", "020-c.json"});
    CHECK(s->flags.contains("Squadala_FightPlayerCount"));
    CHECK(set::Parse(File(""))->bits == 0);
    // The extra bit is what the extra line says, in any order.
    CHECK(set::Parse("coop-enemies 1\nbits 6\nbuilt " + kBuilt + "\nextra -\n")->bits == set::bits::enhanced);
}

TEST_CASE("enemy set: a manifest of a newer format gives no set and is known as such") {
    const std::string newer = "coop-enemies 1\r\nsource randomizer-1\r\nunknown foundation\r\n";
    CHECK_FALSE(set::Parse(newer));
    CHECK(set::SaysUnknown(newer));
    CHECK_FALSE(set::SaysUnknown(File("")));
    CHECK_FALSE(set::SaysUnknown("coop-enemies 2\nunknown foundation\n"));
    CHECK_FALSE(set::SaysUnknown(""));
    set::Load("");
    CHECK_FALSE(set::Unknown());
}

TEST_CASE("enemy set: what HELLO says of it") {
    set::Put(std::nullopt);
    CHECK_FALSE(set::ForHello());
    {
        const Playing on("", kExtra);
        const auto files = set::ForHello();
        REQUIRE(files);
        CHECK(files->built == set::Now()->built);
        CHECK(files->extra == set::Now()->extra);
        CHECK(files->extra[1] == 0x23);
        CHECK(files->bits == set::Now()->bits);
        CHECK((files->bits & coop::protocol::EnemyFiles::kExtra) != 0);
    }
    CHECK_FALSE(set::ForHello());
}

TEST_CASE("enemy set: a file it cannot use is no set") {
    CHECK_FALSE(set::Parse(""));
    CHECK_FALSE(set::Parse("coop-enemies 2\nbuilt " + kBuilt + "\nextra -\n"));
    CHECK_FALSE(set::Parse("coop-enemies 1\nextra -\n"));
    CHECK_FALSE(set::Parse("coop-enemies 1\nbuilt " + kBuilt + "\n"));
    CHECK_FALSE(set::Parse("coop-enemies 1\nbuilt " + kBuilt + "a\nextra -\n"));
    CHECK_FALSE(set::Parse("coop-enemies 1\nbuilt " + kBuilt + "\nextra x\n"));
    CHECK_FALSE(set::Parse("coop-enemies 1\nbuilt " + kBuilt + "\nextra -\nbits 8\n"));
    set::Load("");
    CHECK(set::Now() == nullptr);
    CHECK_FALSE(set::Load("no such file"));
    CHECK(set::Lines() == std::vector<std::string>{"none"});
    CHECK_FALSE(set::HasFlag("Squadala_FightPlayerCount"));
}

TEST_CASE("enemy set: bad shot lines are left out and said") {
    const auto s = set::Parse(File("shot A Obj_Pot shared\nshot A Enemy_Moblin\nshot A Enemy_Moblin shared more\nshot " +
                                   std::string(65, 'x') + " Enemy_Moblin shared\nshot B Enemy_Moblin per_player\n"));
    REQUIRE(s);
    CHECK(s->bad == 4);
    CHECK(s->shots.size() == 1);
    std::string many;
    for (int i = 0; i < 70; ++i) many += "shot S" + std::to_string(i) + " Enemy_Moblin per_player\n";
    const auto m = set::Parse(File(many));
    REQUIRE(m);
    CHECK(m->shots.size() == set::kMaxShots);
    CHECK(m->bad == 6);
    const Playing on("shot A Enemy_Moblin\nskipped 1\nskip 010-a.json\nshot B Enemy_Moblin odd\n");
    const auto lines = set::Lines();
    REQUIRE(lines.size() == 4);
    CHECK(lines[1].starts_with("1 shot lines left out"));
    CHECK(lines[2] == "B: each game keeps its own (unknown sync word odd)");
    CHECK(lines[3] == "the randomizer left out 1 enemy files: 010-a.json");
}

TEST_CASE("enemy set: a shared clone goes by its own maker, never its donor's") {
    const char* shot = "Octorok_Bullet_Enemy_Moblin_Club";
    // With no list the name's start still says Octorok, as before.
    CHECK(By(shot, "Enemy_Octorok", Owner::ours) == Verdict::send);
    const Playing on("shot Octorok_Bullet_Enemy_Moblin_Club Enemy_Moblin_Club shared\n"
                     "shot Dodongo_Bullet_Fire_Enemy_Stalfos Enemy_Stalfos shared\n");
    CHECK(es::IsEnemyShot(shot));
    CHECK(CoopSpawn::IsShared(shot));
    CHECK_FALSE(es::IsSplitShot(shot));
    CHECK(es::MakersOf(shot) == std::vector<std::string_view>{"Enemy_Moblin_Club"});
    CHECK(By(shot, "Enemy_Moblin_Club", Owner::ours) == Verdict::send);
    CHECK(By(shot, "Enemy_Moblin_Club", Owner::theirs) == Verdict::hide);
    CHECK(By(shot, "Enemy_Moblin_Club", Owner::unknown) == Verdict::keep);
    CHECK(By(shot, "Enemy_Octorok", Owner::ours) == Verdict::keep);
    CHECK(By(shot, "Enemy_Moblin_Club_Big", Owner::ours) == Verdict::keep);  // (exact)
    // A donor each game keeps its own of: the clone's own word decides.
    CHECK(es::IsSplitShot("Dodongo_Bullet_Fire"));
    CHECK_FALSE(es::IsSplitShot("Dodongo_Bullet_Fire_Enemy_Stalfos"));
    CHECK(By("Dodongo_Bullet_Fire_Enemy_Stalfos", "Enemy_Stalfos", Owner::theirs) == Verdict::hide);
    // A copy's own is refused at the create.
    es::NoteShooters({{"Enemy_Moblin_Club", {0, 0, 0}, Owner::theirs, 7}}, 1);
    CHECK(es::StopAtCreate(shot, {1, 0, 0}, 7));
    es::NoteShooters({}, 1);
}

TEST_CASE("enemy set: a custom enemy as a clone's maker") {
    CoopEnemyBase::Set({{"Enemy_C_BigOcto", "Enemy_MiddleBoss_BigOcto"}, {"Enemy_C_Club", "Enemy_Moblin_Club"}});
    {
        const Playing on("shot Octorok_Bullet_Enemy_C_BigOcto Enemy_C_BigOcto shared\n"
                         "shot SkullKid_Bullet_Enemy_Moblin_Club Enemy_Moblin_Club shared\n");
        CHECK(By("Octorok_Bullet_Enemy_C_BigOcto", "Enemy_C_BigOcto", Owner::ours) == Verdict::send);
        CHECK(By("Octorok_Bullet_Enemy_C_BigOcto", "Enemy_MiddleBoss_BigOcto", Owner::ours) == Verdict::keep);
        CHECK(es::MakerRange("Octorok_Bullet_Enemy_C_BigOcto") == es::MakerRange("FlareDancer_Bullet_FireBall"));
        // A custom enemy made from a changed one fires what it fires.
        CHECK(By("SkullKid_Bullet_Enemy_Moblin_Club", "Enemy_C_Club", Owner::theirs) == Verdict::hide);
    }
    CoopEnemyBase::Set({});
}

TEST_CASE("enemy set: per player, beams and unknown words are never sent") {
    const Playing on("shot Octorok_Bullet_Enemy_A Enemy_A per_player\nshot Twinrova_Bullet_Beam_Enemy_A Enemy_A lasting_beam\n"
                     "shot BeamosBeam_Enemy_A Enemy_A lasting_beam\nshot Octorok_Bullet_Enemy_B Enemy_B odd\n"
                     "shot Strange_Enemy_A Enemy_A shared\nshot Octorok_Bullet_Two Enemy_A shared\n"
                     "shot Octorok_Bullet_Two Enemy_B lasting_beam\n");
    // Strange_: the server would refuse it as a made actor and count it toward the auto-kick.
    CHECK(coop::protocol::spawn_guard::KindOf("Strange_Enemy_A", false) == coop::protocol::spawn_guard::Kind::refused);
    for (const char* shot : {"Octorok_Bullet_Enemy_A", "Octorok_Bullet_Enemy_B", "Strange_Enemy_A", "Octorok_Bullet_Two"}) {
        CAPTURE(shot);
        CHECK(es::IsSplitShot(shot));
        for (const Owner owner : {Owner::ours, Owner::theirs}) {
            CHECK(By(shot, "Enemy_A", owner) == Verdict::keep);
            CHECK(By(shot, "Enemy_Octorok", owner) == Verdict::keep);
        }
        CHECK_FALSE(CoopObjects::IsShared(shot));
    }
    for (const char* beam : {"Twinrova_Bullet_Beam_Enemy_A", "BeamosBeam_Enemy_A"}) {
        CAPTURE(beam);
        CHECK(es::IsLastingBeam(beam));
        CHECK_FALSE(es::IsEnemyShot(beam));
        CHECK_FALSE(CoopSpawn::IsShared(beam));
        CHECK_FALSE(CoopObjects::IsShared(beam));
        CHECK(es::MakersOf(beam).empty());
    }
    CHECK(set::ShotOf("Octorok_Bullet_Two")->note == "its makers name different sync words");
}

TEST_CASE("enemy set: a name of the game's own tables always wins") {
    const Playing on("shot Octorok_Bullet Enemy_A per_player\nshot BeamosBeam Enemy_A shared\n"
                     "shot DungeonBossGanondrof_Bullet_LightBall Enemy_A lasting_beam\n");
    CHECK(es::MakersOf("Octorok_Bullet") == std::vector<std::string_view>{"Enemy_Octorok"});
    CHECK_FALSE(es::IsSplitShot("Octorok_Bullet"));
    CHECK(es::IsLastingBeam("BeamosBeam"));
    CHECK_FALSE(es::IsEnemyShot("BeamosBeam"));
    CHECK(es::IsRallyBall("DungeonBossGanondrof_Bullet_LightBall"));
}
