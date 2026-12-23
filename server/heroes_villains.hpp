// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains in the server (docs/heroes-villains.md, "Rules"): sides,
// the take rules, cooldowns, Hero respawns and Villain lives, rounds and the
// PvP side filter. Pure: the Session feeds it players, messages and the clock
// and sends what it returns. Players are their numbers (1 to kMaxPlayers).
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/messages.hpp"

namespace coop::server {

struct HvOut {
  std::uint8_t to = 0;  // 0: every player
  protocol::Message message;
};

struct HvResult {
  std::vector<HvOut> out;
  std::vector<protocol::ObjectId> unlock;  // possessions that ended: the owner lock goes
};

// What the Session knows of the enemy a Villain asks to take.
struct HvTarget {
  bool known = false;          // the server has it (present in the asker's game)
  bool dead = false;           // removed or dead
  bool boss_or_group = false;  // a boss, a group's member or root
  bool in_reach = false;          // same scene as the asker and within reach of its Link
  bool busy = false;           // the asker is paused, loading, down or in an event
  bool boss_room = false;  // the asker is in a boss room whose fight runs: nothing is takeable
  std::optional<double> hero_m{};  // metres from it to the nearest Hero there (none known: nothing)
  std::optional<double> shielded_m{};  // the same to the nearest shielded Hero (shielded())
  bool engaged = false;  // by the host's Ambush protection rules (Session::on_possess_ask)
  bool outside = false;  // not in the running round's area
};

class HeroesVillains {
 public:
  static constexpr std::uint64_t kRoundTellUs = 10'000'000;  // ROUND_STATE every 10 s while a round runs
  static constexpr std::uint64_t kLeaveHitUs = 3'000'000;    // no leave this soon after a hit on the enemy
  static constexpr std::uint64_t kLeftDeathUs = 10'000'000;  // a left enemy that dies this soon costs the life
  static constexpr std::uint64_t kAwayUs = 30'000'000;       // a Hero this long outside the round's area is out of it
  static constexpr std::uint64_t kRaiseGapUs = 1'000'000;    // a second RAISE_ASK this soon is dropped
  static constexpr double kShieldTakeM = 6.0;  // no take this near a shielded Hero, whatever the host's metres

  // In force: the host wants it (staged) and its Start passed (started; design-hv-setup-menu-0144).
  bool on() const { return settings_.on; }
  // The host wants the mode (heroes_villains on): sides are picked and the setup is checked, nothing else runs.
  bool staged() const { return wanted_; }
  protocol::HvStage stage() const {
    return started_ ? protocol::HvStage::started : wanted_ ? protocol::HvStage::staged : protocol::HvStage::off;
  }
  std::uint32_t setup_number() const { return setup_number_; }
  std::uint8_t setup_flags() const { return setup_flags_; }
  // Phase 2: the place the running setup started in (a kHvPlaces scene; "" the whole world or not started), fixed at
  // start() from the host's kept hv_place; a later hv_place counts at the next Start. kept_place: the host's hv_place now.
  const std::string& place() const { return place_; }
  const std::string& kept_place() const { return settings_.place; }
  // The side a player is on while staged or started (side(): only while in force, else a Hero).
  protocol::HvSide staged_side(std::uint8_t player) const;
  // The host's Start (the Session checked the preflight): the mode is in force with the sides as staged, counts full.
  // Nothing when not staged or already started.
  HvResult start(std::uint8_t flags, std::uint64_t now_us);
  // The host's Stop: staged again; possessions released, the round over, the sides kept.
  HvResult stop(std::uint64_t now_us);
  const protocol::HvSettings& settings() const { return settings_; }
  protocol::HvSide side(std::uint8_t player) const;
  bool possessing(std::uint8_t player) const;
  std::optional<protocol::ObjectId> possession(std::uint8_t player) const;
  protocol::RoundPhase phase() const { return phase_; }
  // PLAYER_STATUS bits of a player.
  void status(std::uint8_t player, std::uint8_t bits, std::uint64_t now_us);
  // Downed, away (a text box, an event, a menu, a load, dead) or just back: no Villain hits them.
  bool shielded(std::uint8_t player, std::uint64_t now_us) const;
  // The enemy a Villain is in took a hit.
  void hit(std::uint8_t player, std::uint64_t now_us);
  // A hit landed between this player and another: a Villain in an enemy is revealed (POSSESS_STATE to all, once).
  HvResult reveal(std::uint8_t player);
  // An enemy died for the server: one left a moment ago costs its leaver a life.
  HvResult removed(const protocol::ObjectId& id, std::uint64_t now_us);
  std::uint8_t left(std::uint8_t player) const;  // respawns or lives left, kHvUnlimited

  // Malice (kHvMaliceRaise points a raise, at most kHvMaliceMax): a Villain's meter now; 0 for a Hero or with it off.
  std::uint16_t malice(std::uint8_t player, std::uint64_t now_us) const;
  // A Villain's hit landed on a Hero. Counts at most once a second, so a stream of hits farms nothing.
  void hurt(std::uint8_t attacker, std::uint8_t victim, std::uint64_t now_us);
  // Pays for one raise; false: not enough.
  bool spend_malice(std::uint8_t player, std::uint64_t now_us);
  // RAISE_ASK. False: within kRaiseGapUs of that player's last one (dropped, no answer).
  bool raise_due(std::uint8_t player, std::uint64_t now_us);
  // None when the raise may go, else the reason: the take rules that need no target (of `t` only in_reach, busy,
  // boss_room, outside, hero_m and shielded_m count, all of the place asked for), Malice spawns on and 100 points.
  protocol::PossessReason check_raise(std::uint8_t player, std::string_view kind, const HvTarget& t,
                                      std::uint64_t now_us) const;
  // The answer to ask number `ask`, to the asker; `why` none pays for it.
  HvResult raise_answer(std::uint8_t player, std::uint8_t ask, protocol::PossessReason why, std::uint64_t now_us);

  // The host's MOD_SETTINGS. Off: every Villain a Hero, every possession released, the round over. On: staged (everyone
  // a Hero, the sides open); it is in force only after start().
  HvResult set_settings(const protocol::HvSettings& s, std::uint64_t now_us);
  HvResult join(std::uint8_t player, std::uint64_t now_us);  // a Hero; SIDE_STATE and ROUND_STATE to it
  HvResult leave(std::uint8_t player, std::uint64_t now_us);
  // design-player-left-hold-0153: a dropped player's place waits for its rejoin (the Session's seat hold). away: its
  // possession is released, all else stays (side, lives, a downed state) and counts for the round's end; it earns no
  // Malice, its time outside the area stands, and it is no Hero up when the time runs out. Nobody is told: the sides
  // did not change. back: in again, answered as a join. Not back in time: leave.
  HvResult away(std::uint8_t player, std::uint64_t now_us);
  HvResult back(std::uint8_t player, std::uint64_t now_us);
  HvResult pick(std::uint8_t player, std::uint8_t side, std::uint64_t now_us);  // SIDE_PICK
  // SIDE_SET, the host's (the session checks that): only while the host assigns; past the Villain number and in a
  // running round too. A downed Hero switches once up.
  HvResult assign(std::uint8_t player, std::uint8_t side, std::uint64_t now_us);
  HvResult dbno(std::uint8_t player, protocol::DbnoState state, std::uint64_t now_us);

  // POSSESS_ASK: none when it may be taken (then the Session gives the owner and calls took), else the reason.
  protocol::PossessReason check_take(std::uint8_t player, const protocol::ObjectId& id, std::string_view kind,
                                     const HvTarget& t, std::uint64_t now_us) const;
  HvResult took(std::uint8_t player, const protocol::ObjectId& id, std::uint16_t epoch, std::uint64_t now_us);
  HvResult refused(std::uint8_t player, const protocol::ObjectId& id, protocol::PossessReason why,
                   std::uint64_t now_us) const;
  // POSSESS_STATE from a Villain's game: released or died. False: not its possession (dropped).
  bool from_owner(std::uint8_t player, const protocol::PossessState& m, std::uint64_t now_us, HvResult& r);
  // The possessed enemy left the server (unloaded): released, as the Villain's game would.
  HvResult gone(std::uint8_t player, std::uint64_t now_us);

  // ROUND_STATE from a player: the host's start (1) or stop (0); false: dropped.
  // `scene`: the host's, which a round with "area" is bound to. A setup started in a place (place()): the round's
  // area is that place, and it starts only while the host stands there.
  bool round_from(bool host, std::uint8_t phase, std::uint64_t now_us, HvResult& r, const std::string& scene = {});
  // ROUND_STATE {ended, the Heroes} from a player: its game saw the last boss beaten. Open world only (Rounds off), from
  // a Hero or the host; false: dropped. The first in a match is told to everyone, once; nothing is kept as the phase,
  // so a later joiner is told no win.
  bool beaten(bool host, std::uint8_t player, std::uint64_t now_us, HvResult& r);
  // The scene a player's game is in.
  void place(std::uint8_t player, const std::string& scene);
  // The running round's scene; empty: anywhere.
  const std::string& area() const { return area_; }
  HvResult tick(std::uint64_t now_us);

  // PVP_STRIKE / PVP_HIT between two players: dropped when false (mode on only; off, the Session's PvP rules).
  bool hit_allowed(std::uint8_t attacker, std::uint8_t victim, std::uint64_t now_us) const;

  void reset() { *this = HeroesVillains{}; }

  // The rules in force: a running round's frozen ones, else the host's now.
  const protocol::HvSettings& rules() const;

 private:
  struct Player {
    protocol::HvSide side = protocol::HvSide::hero;
    protocol::SideReason reason = protocol::SideReason::taken;
    std::uint64_t villain_since = 0;  // order of becoming a Villain (newest go first when the host lowers the number)
    std::optional<protocol::HvSide> wants;  // a switch for later: once a downed Hero is up, or the round ends
    protocol::DbnoState dbno = protocol::DbnoState::up;
    bool out = false;  // a Hero spectating with no respawn left
    bool infected = false;  // Infection: a Hero again when the round ends
    std::optional<protocol::ObjectId> taken;
    std::uint16_t epoch = 0;
    bool revealed = false;  // this take: a hit has landed either way
    std::uint64_t cooldown_until = 0;
    std::uint64_t hit_until = 0;   // no leave before this
    std::optional<protocol::ObjectId> left;  // the enemy last left, and when
    std::uint64_t left_at = 0;
    std::uint8_t status = 0;       // PLAYER_STATUS
    std::uint64_t grace_until = 0;
    std::uint8_t hero_left = protocol::kHvUnlimited;
    std::uint8_t villain_left = protocol::kHvUnlimited;
    double malice = 0;             // points at malice_at; time adds to it
    std::uint64_t malice_at = 0;
    std::optional<std::uint64_t> hurt_at;  // the last hit that earned Malice
    std::optional<std::uint16_t> malice_told;  // the whole raises its game was last told (none: tell it)
    std::optional<std::uint64_t> raise_at;     // its last RAISE_ASK looked at
    std::string scene;
    std::optional<std::uint64_t> away_since;  // a Hero outside the round's area
    bool forfeit = false;                     // stayed away: out of this round
    std::optional<std::uint64_t> dropped_at;  // away(): its game is gone since then, its place kept
    // back(): the downed state it dropped with. Its game tells one only when it is not up, so it counts as up until
    // then; the same state told again is the old one, already paid for.
    std::optional<protocol::DbnoState> dropped_as;
    bool dropped_out = false;                 // (out, with that state)
    std::uint8_t banished = 0;                // this round's score
    std::uint8_t taken_out = 0;
  };

  protocol::SideState side_state() const;
  protocol::RoundState round_state(std::uint64_t now_us) const;
  void tell_sides(HvResult& r) const;
  // What a player coming in is told: the sides, the round, the takes running.
  void tell_in(std::uint8_t player, std::uint64_t now_us, HvResult& r);
  void tell_round(HvResult& r, std::uint64_t now_us);
  void refill();
  // Swap sides: the round's number of Villain places goes to who was a Villain least recently.
  bool swap_sides(std::uint64_t now_us);
  std::string area_;
  double malice_points(const Player& p, std::uint64_t now_us) const;
  void add_malice(Player& p, double points, std::uint64_t now_us);  // (0: only settles the time passed)
  void start_malice(Player& p, std::uint64_t now_us) const;
  // MALICE_STATE to each Villain whose whole raises are not what its game was last told.
  void tell_malice(HvResult& r, std::uint64_t now_us);
  bool near_hero(const HvTarget& t) const;  // "No takes near a Hero", and the shielded Heroes' own distance
  void become(std::uint8_t player, protocol::HvSide side, protocol::SideReason why, std::uint64_t now_us);
  void release(std::uint8_t player, protocol::PossessReason why, std::uint8_t cooldown_s, std::uint64_t now_us,
               HvResult& r);
  // The newest Villains past the host's number become Heroes; true if any did.
  bool lower_villains(std::uint64_t now_us, HvResult& r);
  // The switches asked for during a round; true if any took effect.
  bool apply_wants(std::uint64_t now_us);
  void end_round(protocol::RoundWinner w, std::uint64_t now_us, HvResult& r);
  void check_end(std::uint64_t now_us, HvResult& r);
  // Open world: no Hero is up or still down (its Game Over comes first) and none has a respawn left, told once
  // (ROUND_STATE {ended, the Villains}); the respawns are full again once a Hero is up. The match goes on.
  void check_open(std::uint64_t now_us, HvResult& r);
  // Open world's end of a kind: ROUND_STATE {ended, w} to all, then the phase as it is (none).
  void tell_once(protocol::RoundWinner w, std::uint64_t now_us, HvResult& r);
  std::uint8_t villains() const;  // (a dropped one whose place is kept too)
  std::size_t here(protocol::HvSide side) const;  // the players of that side whose game is in
  // How many may be Villains: the host's number, or (auto) one for every two Heroes, at least one.
  std::size_t villain_cap() const;
  std::uint16_t cooldown_tenths(const Player& p, std::uint64_t now_us) const;

  protocol::HvSettings settings_;  // on: in force (wanted_ and started_)
  bool wanted_ = false;            // the host's heroes_villains
  bool started_ = false;
  std::uint32_t setup_number_ = 0;  // each accepted Start, from 1
  std::uint8_t setup_flags_ = 0;
  std::string place_;  // the started setup's place (place())
  protocol::HvSettings round_settings_;  // frozen at a round's start
  std::map<std::uint8_t, Player> players_;
  std::uint64_t order_ = 0;
  protocol::RoundPhase phase_ = protocol::RoundPhase::none;
  protocol::RoundWinner winner_ = protocol::RoundWinner::none;
  bool won_ = false;      // Open world: this match's win was told
  bool stopped_ = false;  // Open world: every Hero was taken out, none is up since
  std::uint64_t round_end_us_ = 0;
  std::uint64_t round_told_us_ = 0;
};

}  // namespace coop::server
