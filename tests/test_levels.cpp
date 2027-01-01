// Classic levels checks (an OpenCross feature): the experience curve, what a victory pays to the party and to the characters outside
// it, the growth of a level-up with hand-worked numbers, the cheats, and the levels in the save. Uses synthetic tables, no game files.
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "battle/battle.h"
#include "battle/rules.h"
#include "core/features.h"
#include "game/game_session.h"
#include "game/new_game.h"
#include "game/new_game_plus.h"
#include "save/cc_save.h"
#include "ui/menu/game_state.h"

using namespace oc;
using namespace oc::battle;

namespace {
int failures = 0;
#define CHECK(x)                                              \
  do {                                                        \
    if (!(x)) {                                               \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); \
      ++failures;                                             \
    }                                                         \
  } while (0)
#define CHECK_EQ(lhs, rhs)                                                                             \
  do {                                                                                             \
    const long long va_ = (lhs), vb_ = (rhs);                                                      \
    if (va_ != vb_) {                                                                              \
      std::printf("FAIL %s:%d %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #lhs, #rhs, va_, vb_); \
      ++failures;                                                                                  \
    }                                                                                              \
  } while (0)

using Stats = std::array<int, 7>;

// One scene with one male enemy of `enemy_hp` max HP and 25 gold; every star row is {8 battles, 7 tenths, step 1}; the growth table
// opens cell 12 for growth column 0 at star 1 and cell 23 at star 2.
data::GameTables make_tables(int enemy_hp) {
  data::GameTables tables;
  tables.elements.resize(2);
  auto& beam = tables.elements[1];
  beam.raw[0] = 1, beam.raw[1] = 1, beam.raw[5] = 0x80, beam.raw[6] = 1, beam.raw[8] = 12, beam.raw[0xC] = 20;
  tables.enemies.resize(1);
  auto& enemy = tables.enemies[0];
  enemy.raw[0x16] = static_cast<u8>(enemy_hp), enemy.raw[0x17] = static_cast<u8>(enemy_hp >> 8);
  enemy.raw[0x15] = 0x40;
  enemy.raw[0x18] = 4, enemy.raw[0x1A] = 100, enemy.raw[0x1C] = 4;
  enemy.raw[0x1E] = 13, enemy.raw[0x1F] = 10, enemy.raw[0x2E] = 100, enemy.raw[0xA2] = 25, enemy.raw[0x2C] = 150;
  enemy.raw[1] = 0x80;
  tables.scenes.resize(1);
  auto& scene = tables.scenes[0];
  scene.raw.fill(0);
  scene.raw[0] = 0, scene.raw[1] = 0xFF, scene.raw[2] = 0xFF, scene.raw[3] = 1;
  tables.growth.assign(100, {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF});
  tables.growth[1][0] = 12;
  tables.growth[2][0] = 23;
  tables.star_rows.assign(100, {8, 7, 1, 0});
  tables.drops.resize(1);
  return tables;
}

// A level 1 member at Serge's starting stats, with the pending deltas HP 16, ATK 20, DEF 12, EVD 8, MAG 1: at 7 tenths the minor
// growth aims at 11, 13, 8, 5 and 1 above the snapshot.
PartyMember make_member(int id) {
  PartyMember member;
  member.char_id = id;
  member.name = "A";
  member.stat = {50, 9, 5, 85, 8, 7, 7};
  member.hp = 50;
  member.snap = member.stat;
  member.pending = {16, 20, 12, 0, 8, 1, 0};
  member.lv99 = {850, 88, 78, 95, 25, 52, 43};
  member.innate = 0x08;
  member.dur = 13;
  member.cells[0] = 0x4001;
  member.unlocked[0] = true;
  member.cells[12] = 0x4001;
  member.cells[23] = 0x4001;
  return member;
}

struct NullBrain final : EnemyBrain {
  EnemyAction choose(const Battle&, int, Rng&) override {
    EnemyAction action;
    action.kind = EnemyAction::Kind::None;
    return action;
  }
};

BattleOptions levels_on(int exp_percent = 100, int reserve_percent = 75) {
  BattleOptions opt;
  opt.levels = {true, exp_percent, reserve_percent};
  return opt;
}

// A fight against the one enemy, won by the first party member's first attack. Every roll is the lowest one: no pending delta but the
// 2 max HP every roll adds.
struct Fight {
  data::GameTables tables;
  ScriptedRng rng{ScriptedRng::Fallback::Lo};
  NullBrain brain;
  Battle battle{tables, rng, brain};
  explicit Fight(int enemy_hp) : tables(make_tables(enemy_hp)) {}
  bool start(std::vector<PartyMember> party, const BattleOptions& opt, const Battle::Cheats& cheats = {}) {
    rng.push(0);
    rng.push(100);
    if (!battle.start(std::move(party), 0, opt)) return false;
    battle.set_cheats(cheats);
    return true;
  }
  void knock_out(int unit) {
    battle.unit_mut(unit).hp = 0;
    battle.unit_mut(unit).lo |= st::kKO;
  }
  bool finish() {
    battle.unit_mut(3).hp = 1;
    Command attack;
    attack.kind = Command::Kind::Attack;
    attack.actor = 0;
    attack.chain = {2};
    return battle.apply(attack) && battle.outcome() == Outcome::Victory;
  }
  bool win(std::vector<PartyMember> party, const BattleOptions& opt, const Battle::Cheats& cheats = {}) {
    return start(std::move(party), opt, cheats) && finish();
  }
};

// ------------------------------------------------------------------------------------------------ the addon
// Off by default, with the rate and the reserve share the battle's own defaults; the player's overrides stay in their ranges.
void test_feature() {
  const features::Feature* feature = features::find(features::table(), "ClassicLevels");
  CHECK(feature && feature->id == features::kClassicLevels && feature->player);
  const features::Resolved none = features::resolve({}, {});
  const BattleOptions::Levels defaults;
  CHECK(!none.enabled(features::kClassicLevels));
  CHECK_EQ(none.value(features::kClassicLevels, "Mode"), kNormalMode);
  CHECK_EQ(none.value(features::kClassicLevels, "ExpRate"), defaults.exp_percent);
  CHECK_EQ(none.value(features::kClassicLevels, "ReserveShare"), defaults.reserve_percent);
  const std::vector<std::pair<std::string, std::string>> overrides = {
      {"ClassicLevels.Enabled", "1"}, {"ClassicLevels.Mode", "9"}, {"ClassicLevels.ExpRate", "5000"}, {"ClassicLevels.ReserveShare", "0"}};
  const features::Resolved player = features::resolve({}, overrides);
  CHECK(player.enabled(features::kClassicLevels));
  CHECK_EQ(player.value(features::kClassicLevels, "Mode"), kHardMode);
  CHECK_EQ(player.value(features::kClassicLevels, "ExpRate"), 1000);
  CHECK_EQ(player.value(features::kClassicLevels, "ReserveShare"), 0);
}

// ------------------------------------------------------------------------------------------------ the curve
void test_curve() {
  CHECK_EQ(exp_to_next(1), 430);
  CHECK_EQ(exp_to_next(2), 860);
  CHECK_EQ(exp_to_next(98), 42140);
  CHECK_EQ(exp_to_next(99), 0);
  CHECK_EQ(exp_to_next(0), 0);
  CHECK_EQ(exp_at_level(1), 0);
  CHECK_EQ(exp_at_level(2), 430);
  CHECK_EQ(exp_at_level(3), 1290);
  CHECK_EQ(exp_at_level(49), 505680);
  CHECK_EQ(exp_at_level(99), 2085930);
  CHECK_EQ(exp_at_level(150), 2085930);
  CHECK_EQ(exp_at_level(-3), 0);
  // Every step is the difference of its two totals, and a total is the first experience of its level.
  for (int level = 1; level < kMaxLevel; ++level) {
    CHECK_EQ(exp_at_level(level + 1) - exp_at_level(level), exp_to_next(level));
    CHECK_EQ(level_of_exp(exp_at_level(level + 1)), level + 1);
    CHECK_EQ(level_of_exp(exp_at_level(level + 1) - 1), level);
  }
  CHECK_EQ(level_of_exp(0), 1);
  CHECK_EQ(level_of_exp(-50), 1);
  CHECK_EQ(level_of_exp(2000000000), 99);
  CHECK_EQ(level_progress(1, 0), 0);
  CHECK_EQ(level_progress(1, 215), 500);
  CHECK_EQ(level_progress(1, 429), 997);
  CHECK_EQ(level_progress(2, 430), 0);
  CHECK_EQ(level_progress(2, 0), 0);
  CHECK_EQ(level_progress(2, 5000), 1000);
  CHECK_EQ(level_progress(98, exp_at_level(98) + 21070), 500);
  CHECK_EQ(level_progress(99, 0), 1000);
  CHECK_EQ(level_progress(0, 215), 500);
  CHECK_EQ(enemy_exp(32), 32);
  CHECK_EQ(enemy_exp(-5), 0);
  CHECK_EQ(enemy_exp(32767), 32767);
  CHECK_EQ(enemy_exp(32768), 0);
  CHECK_EQ(enemy_exp(65535), 0);
  CHECK_EQ(mode_exp_percent(kStoryMode), 200);
  CHECK_EQ(mode_exp_percent(kNormalMode), 100);
  CHECK_EQ(mode_exp_percent(kHardMode), 70);
  CHECK_EQ(mode_exp_percent(-1), 100);
  CHECK_EQ(mode_exp_percent(3), 100);
  CHECK(std::string_view(mode_name(kStoryMode)) == "Story");
  CHECK(std::string_view(mode_name(kNormalMode)) == "Normal");
  CHECK(std::string_view(mode_name(kHardMode)) == "Hard");
  CHECK(std::string_view(mode_name(3)) == "Normal");
  CHECK_EQ(exp_share(300, 75), 225);
  CHECK_EQ(exp_share(101, 75), 75);
  CHECK_EQ(exp_share(300, 0), 0);
  CHECK_EQ(exp_share(300, -10), 0);
  CHECK_EQ(exp_share(30000, 1000), 300000);
}

// ------------------------------------------------------------------------------------------------ a victory
void test_off() {
  // Off, a victory pays no experience and the star growth runs: progress 1 of 8, ATK 9 toward 9 + 13 gains (13 x sqrt(1/8) x 0.5 =
  // 2.30 ->) 3.
  Fight fight(300);
  CHECK(fight.win({make_member(0)}, {}));
  const Rewards& rewards = fight.battle.rewards();
  CHECK(!rewards.levels);
  CHECK_EQ(rewards.exp, 0);
  CHECK_EQ(rewards.exp_gains[0], 0);
  CHECK_EQ(rewards.level_ups[0], 0);
  CHECK_EQ(fight.battle.unit(3).exp, 0);
  CHECK_EQ(fight.battle.party()[0].level, 1);
  CHECK_EQ(fight.battle.party()[0].exp, 0);
  CHECK_EQ(fight.battle.growth().progress, 1);
  CHECK_EQ(rewards.gains[0][1], 3);
}

void test_level_up() {
  // The enemy's record max HP is its experience (its own max HP is 5 % higher, a male's): 430 is the whole step from level 1.
  Fight fight(430);
  CHECK(fight.win({make_member(0)}, levels_on()));
  CHECK_EQ(fight.battle.unit(3).max_hp, 451);
  CHECK_EQ(fight.battle.unit(3).exp, 430);
  const Rewards& rewards = fight.battle.rewards();
  CHECK(rewards.levels);
  CHECK(!rewards.star_up);
  CHECK_EQ(rewards.gold, 25);
  CHECK_EQ(rewards.exp, 430);
  CHECK_EQ(rewards.exp_gains[0], 430);
  CHECK_EQ(rewards.level_ups[0], 1);
  // The level-up is star 0's growth: the minor growth's whole aim and then the pending delta. HP 11 + 16, ATK 13 + 20, DEF 8 + 12,
  // EVD 5 + 8, MAG 1 + 1.
  CHECK(rewards.gains[0] == (Stats{27, 33, 20, 0, 13, 2, 0}));
  const PartyMember& member = fight.battle.party()[0];
  CHECK_EQ(member.level, 2);
  CHECK_EQ(member.exp, 430);
  CHECK(member.stat == (Stats{77, 42, 25, 85, 21, 9, 7}));
  // The new level starts as a star does: the stats are the snapshot and the next pending deltas are rolled, at star 1 (lowest rolls: 0,
  // and the 2 of max HP).
  CHECK(member.snap == member.stat);
  CHECK(member.pending == (Stats{2, 0, 0, 0, 0, 0, 0}));
  // The grid opens the growth table's cells of the stars 0 and 1, not star 2's.
  CHECK(member.unlocked[0] && member.unlocked[12] && !member.unlocked[23]);
  // The stars do not move in a normal fight, and the star growth's progress is left alone.
  CHECK_EQ(fight.battle.growth().star, 0);
  CHECK_EQ(fight.battle.growth().progress, 0);
}

void test_short_of_a_level() {
  Fight fight(429);
  CHECK(fight.win({make_member(0)}, levels_on()));
  const Rewards& rewards = fight.battle.rewards();
  CHECK_EQ(rewards.exp, 429);
  CHECK_EQ(rewards.exp_gains[0], 429);
  CHECK_EQ(rewards.level_ups[0], 0);
  CHECK(rewards.gains[0] == Stats{});
  const PartyMember& member = fight.battle.party()[0];
  CHECK_EQ(member.level, 1);
  CHECK_EQ(member.exp, 429);
  CHECK(member.stat == (Stats{50, 9, 5, 85, 8, 7, 7}));
  CHECK(member.pending == (Stats{16, 20, 12, 0, 8, 1, 0}));
}

void test_two_levels() {
  // 1290 experience are the steps from level 1 and from level 2. The second level-up grows from what the first rolled: max HP pending 2,
  // whose aim at 7 tenths is 1, so 1 + 2 more max HP.
  Fight fight(1290);
  CHECK(fight.win({make_member(0)}, levels_on()));
  const Rewards& rewards = fight.battle.rewards();
  CHECK_EQ(rewards.level_ups[0], 2);
  CHECK(rewards.gains[0] == (Stats{30, 33, 20, 0, 13, 2, 0}));
  const PartyMember& member = fight.battle.party()[0];
  CHECK_EQ(member.level, 3);
  CHECK_EQ(member.exp, 1290);
  CHECK_EQ(member.stat[0], 80);
  CHECK(member.unlocked[12] && member.unlocked[23]);
}

void test_lv99_limit() {
  // ATK 9 with Lv 99 ATK 30: the minor growth's 13 fit, the pending 20 are cut to the 8 left. A stat at its Lv 99 value gains nothing.
  Fight fight(430);
  PartyMember member = make_member(0);
  member.lv99 = {850, 30, 5, 95, 25, 52, 43};
  CHECK(fight.win({member}, levels_on()));
  CHECK_EQ(fight.battle.rewards().gains[0][1], 21);
  CHECK_EQ(fight.battle.party()[0].stat[1], 30);
  CHECK_EQ(fight.battle.rewards().gains[0][2], 0);
  CHECK_EQ(fight.battle.party()[0].pending[1], 0);
  // Max HP stops at 999 whatever the Lv 99 value.
  Fight high(430);
  PartyMember tall = make_member(0);
  tall.stat[0] = tall.snap[0] = tall.hp = 990;
  tall.lv99[0] = 1200;
  CHECK(high.win({tall}, levels_on()));
  CHECK_EQ(high.battle.party()[0].stat[0], 999);
  CHECK_EQ(high.battle.rewards().gains[0][0], 9);
}

void test_shares() {
  // The party's knocked-out member and the characters outside the party take the reserve share, 75 % of 600.
  Fight fight(600);
  BattleOptions opt = levels_on();
  opt.bench = {make_member(7), make_member(5)};
  CHECK(fight.start({make_member(0), make_member(1)}, opt));
  fight.knock_out(1);
  CHECK(fight.finish());
  const Rewards& rewards = fight.battle.rewards();
  CHECK_EQ(rewards.exp, 600);
  CHECK_EQ(rewards.exp_gains[0], 600);
  CHECK_EQ(rewards.level_ups[0], 1);
  CHECK_EQ(rewards.exp_gains[1], 450);
  CHECK_EQ(rewards.level_ups[1], 1);
  CHECK_EQ(fight.battle.party()[1].level, 2);
  CHECK_EQ(fight.battle.party()[1].exp, 450);
  CHECK(rewards.gains[1] == (Stats{27, 33, 20, 0, 13, 2, 0}));
  CHECK(fight.battle.party()[1].stat == (Stats{77, 42, 25, 85, 21, 9, 7}));
  CHECK_EQ(rewards.bench_exp.size(), 2);
  CHECK_EQ(rewards.bench_exp[0], 450);
  CHECK_EQ(rewards.bench_exp[1], 450);
  CHECK_EQ(rewards.bench_level_ups[0], 1);
  CHECK(rewards.bench_gains[1] == (Stats{27, 33, 20, 0, 13, 2, 0}));
  CHECK_EQ(fight.battle.bench()[0].level, 2);
  CHECK_EQ(fight.battle.bench()[1].exp, 450);
  CHECK(fight.battle.bench()[1].stat == (Stats{77, 42, 25, 85, 21, 9, 7}));
  // A reserve share of 0 pays them nothing, one of 100 as much as the party.
  for (const int percent : {0, 100}) {
    Fight other(600);
    BattleOptions share = levels_on(100, percent);
    share.bench = {make_member(7)};
    CHECK(other.start({make_member(0), make_member(1)}, share));
    other.knock_out(1);
    CHECK(other.finish());
    CHECK_EQ(other.battle.rewards().exp_gains[1], percent * 6);
    CHECK_EQ(other.battle.party()[1].level, percent ? 2 : 1);
    CHECK_EQ(other.battle.rewards().bench_exp[0], percent * 6);
    CHECK_EQ(other.battle.bench()[0].level, percent ? 2 : 1);
  }
  // The experience setting scales what the enemies pay before the shares: 200 % of 215 is a level for the party, 322 for the others.
  Fight doubled(215);
  BattleOptions rich = levels_on(200);
  rich.bench = {make_member(7)};
  CHECK(doubled.win({make_member(0)}, rich));
  CHECK_EQ(doubled.battle.rewards().exp, 430);
  CHECK_EQ(doubled.battle.rewards().level_ups[0], 1);
  CHECK_EQ(doubled.battle.rewards().bench_exp[0], 322);
  CHECK_EQ(doubled.battle.rewards().bench_level_ups[0], 0);
}

void test_roll_order() {
  // The level-ups roll in character id order whatever the party slots: characters 0 and 2 get the same pending deltas in either order.
  std::array<Stats, 2> first{}, second{};
  for (int pass = 0; pass < 2; ++pass) {
    data::GameTables tables = make_tables(430);
    GameRng rng(1234);
    NullBrain brain;
    Battle battle(tables, rng, brain);
    CHECK(battle.start(pass == 0 ? std::vector<PartyMember>{make_member(0), make_member(2)} : std::vector<PartyMember>{make_member(2), make_member(0)}, 0,
                       levels_on()));
    battle.set_force_hit(1);
    battle.unit_mut(3).hp = 1;
    Command attack;
    attack.kind = Command::Kind::Attack;
    attack.actor = 0;
    attack.chain = {2};
    CHECK(battle.apply(attack) && battle.outcome() == Outcome::Victory);
    for (const PartyMember& member : battle.party()) (member.char_id == 0 ? first : second)[static_cast<size_t>(pass)] = member.pending;
  }
  CHECK(first[0] == first[1]);
  CHECK(second[0] == second[1]);
  CHECK(first[0] != second[0]);
}

void test_boss() {
  // A boss fight still gives its star and the summon star with it, and the star-up grows nobody: 100 experience are short of a level,
  // and the character outside the party keeps its pending deltas.
  Fight fight(100);
  fight.tables.scenes[0].raw[0x1A] = 0x80;
  BattleOptions opt = levels_on();
  opt.bench = {make_member(7)};
  opt.growth = {4, 3, 2};
  CHECK(fight.win({make_member(0)}, opt));
  const Rewards& rewards = fight.battle.rewards();
  CHECK(rewards.star_up);
  CHECK_EQ(fight.battle.growth().star, 5);
  CHECK_EQ(fight.battle.growth().progress, 0);
  CHECK_EQ(fight.battle.growth().counter, 3);
  CHECK(rewards.gains[0] == Stats{});
  CHECK(rewards.bench_gains[0] == Stats{});
  CHECK_EQ(rewards.exp_gains[0], 100);
  CHECK_EQ(rewards.bench_exp[0], 75);
  CHECK(fight.battle.party()[0].pending == (Stats{16, 20, 12, 0, 8, 1, 0}));
  CHECK(fight.battle.bench()[0].stat == (Stats{50, 9, 5, 85, 8, 7, 7}));
  CHECK(fight.battle.bench()[0].pending == (Stats{16, 20, 12, 0, 8, 1, 0}));
  // At 99 stars a boss gives no star, and still pays its experience.
  Fight last(430);
  last.tables.scenes[0].raw[0x1A] = 0x80;
  BattleOptions full = levels_on();
  full.growth = {99, 0, 5};
  CHECK(last.win({make_member(0)}, full));
  CHECK(!last.battle.rewards().star_up);
  CHECK_EQ(last.battle.growth().star, 99);
  CHECK_EQ(last.battle.growth().counter, 5);
  CHECK_EQ(last.battle.party()[0].level, 2);
}

void test_top_level() {
  // The step from level 98 is 42140, of which the member holds 20000. The level-up that reaches the top takes its growth and ends
  // there: no new snapshot, no roll, and the experience stops at the top level's.
  Fight fight(30000);
  PartyMember member = make_member(0);
  member.level = 98;
  member.exp = exp_at_level(98) + 20000;
  CHECK(fight.win({member}, levels_on()));
  const PartyMember& top = fight.battle.party()[0];
  CHECK_EQ(top.level, 99);
  CHECK_EQ(top.exp, 2085930);
  CHECK_EQ(fight.battle.rewards().exp, 30000);
  CHECK_EQ(fight.battle.rewards().exp_gains[0], 22140);
  CHECK_EQ(fight.battle.rewards().level_ups[0], 1);
  CHECK_EQ(top.stat[1], 42);
  CHECK(top.snap == (Stats{50, 9, 5, 85, 8, 7, 7}));
  CHECK(top.pending == (Stats{16, 20, 12, 0, 8, 1, 0}));
  // At the top level a victory gives the character nothing more.
  Fight again(30000);
  CHECK(again.win({top}, levels_on()));
  CHECK_EQ(again.battle.rewards().exp_gains[0], 0);
  CHECK_EQ(again.battle.rewards().level_ups[0], 0);
  CHECK(again.battle.rewards().gains[0] == Stats{});
  CHECK_EQ(again.battle.party()[0].exp, 2085930);
  // A level that comes without its experience counts from the level's start: level 10 begins at 19350.
  Fight bare(300);
  PartyMember tenth = make_member(0);
  tenth.level = 10;
  CHECK(bare.win({tenth}, levels_on()));
  CHECK_EQ(bare.battle.party()[0].level, 10);
  CHECK_EQ(bare.battle.party()[0].exp, 19650);
  CHECK_EQ(bare.battle.rewards().exp_gains[0], 300);
}

void test_cheats() {
  // Max stat growth: every victory is a level for the party's fighters, however little the enemies pay. The knocked-out member and the
  // characters outside the party keep to their share.
  Fight fight(10);
  BattleOptions opt = levels_on();
  opt.bench = {make_member(7)};
  Battle::Cheats instant;
  instant.instant_growth = true;
  CHECK(fight.start({make_member(0), make_member(1)}, opt, instant));
  fight.knock_out(1);
  CHECK(fight.finish());
  CHECK_EQ(fight.battle.rewards().exp, 10);
  CHECK_EQ(fight.battle.rewards().exp_gains[0], 430);
  CHECK_EQ(fight.battle.rewards().level_ups[0], 1);
  CHECK_EQ(fight.battle.party()[0].level, 2);
  CHECK_EQ(fight.battle.party()[0].exp, 430);
  CHECK_EQ(fight.battle.rewards().exp_gains[1], 7);
  CHECK_EQ(fight.battle.party()[1].level, 1);
  CHECK_EQ(fight.battle.rewards().bench_exp[0], 7);
  CHECK_EQ(fight.battle.bench()[0].level, 1);
  // Growth for everyone: the knocked-out member and the characters outside the party take the whole experience.
  Fight shared(430);
  Battle::Cheats everyone;
  everyone.shared_growth = true;
  CHECK(shared.start({make_member(0), make_member(1)}, opt, everyone));
  shared.knock_out(1);
  CHECK(shared.finish());
  CHECK_EQ(shared.battle.rewards().exp_gains[1], 430);
  CHECK_EQ(shared.battle.party()[1].level, 2);
  CHECK_EQ(shared.battle.rewards().bench_exp[0], 430);
  CHECK_EQ(shared.battle.bench()[0].level, 2);
  // Both: a level for everyone in every victory.
  Fight both(10);
  everyone.instant_growth = true;
  CHECK(both.start({make_member(0), make_member(1)}, opt, everyone));
  both.knock_out(1);
  CHECK(both.finish());
  CHECK_EQ(both.battle.party()[1].level, 2);
  CHECK_EQ(both.battle.bench()[0].level, 2);
  CHECK_EQ(both.battle.rewards().bench_exp[0], 430);
}

void test_tuning() {
  // An enemy group the randomizer moved pays by the max HP it is tuned to.
  Fight fight(300);
  BattleOptions opt = levels_on();
  opt.enemy_tuning[0].hp_percent = 50;
  CHECK(fight.win({make_member(0)}, opt));
  CHECK_EQ(fight.battle.unit(3).exp, 150);
  CHECK_EQ(fight.battle.rewards().exp, 150);
  // New Game+ doubles the enemy's max HP, not what it pays.
  Fight plus(300);
  BattleOptions again = levels_on();
  again.ng_plus = true;
  CHECK(plus.win({make_member(0)}, again));
  CHECK_EQ(plus.battle.unit(3).max_hp, 630);
  CHECK_EQ(plus.battle.rewards().exp, 300);
}

void test_undying() {
  // The Radius tutorial's first enemy slot never dies, so its record pays nothing; the same record in any other scene pays.
  for (const int scene : {0, Battle::kUndyingScene}) {
    data::GameTables tables = make_tables(30000);
    tables.scenes.resize(static_cast<size_t>(Battle::kUndyingScene) + 1, tables.scenes[0]);
    ScriptedRng rng{ScriptedRng::Fallback::Lo};
    NullBrain brain;
    Battle battle{tables, rng, brain};
    rng.push(0);
    rng.push(100);
    CHECK(battle.start({make_member(0)}, scene, levels_on()));
    CHECK_EQ(battle.unit(Battle::kUndyingUnit).exp, scene == Battle::kUndyingScene ? 0 : 30000);
  }
}

void test_state_hash() {
  // Off, a member's level and experience are no part of the battle's state; on, they are.
  const auto hash_of = [](bool on, int level) {
    Fight fight(300);
    PartyMember member = make_member(0);
    member.level = level;
    BattleOptions opt;
    opt.levels.on = on;
    return fight.start({member}, opt) ? fight.battle.state_hash() : 0;
  };
  CHECK(hash_of(false, 1) == hash_of(false, 7));
  CHECK(hash_of(true, 1) != hash_of(true, 7));
  CHECK(hash_of(false, 1) != hash_of(true, 1));
}

// ------------------------------------------------------------------------------------------------ the save
void test_save() {
  using namespace oc::save;
  const std::filesystem::path store = std::filesystem::temp_directory_path() / "oc_test_levels";
  set_wide_store(store);
  SaveSlot slot;
  // Nobody has a level: the block names no side file.
  CHECK(decode_block(encode_block(slot)).tail_entry(tail_tag::kSideFile).empty());
  slot.set_level(0, {12, 30000});
  slot.set_level(43, {99, 2085930});
  // An id that is not a character holds no level.
  slot.set_level(44, {5, 5});
  slot.set_level(-1, {5, 5});
  CHECK(slot.level(44) == CharLevel{} && slot.level(-1) == CharLevel{} && slot.level(7) == CharLevel{});
  const Bytes block = encode_block(slot);
  const SaveSlot back = decode_block(block);
  CHECK(back.tail_entry(tail_tag::kSideFile).size() == 8);
  CHECK(back.level(0) == (CharLevel{12, 30000}));
  CHECK(back.level(43) == (CharLevel{99, 2085930}));
  CHECK(back.level(1) == CharLevel{});
  // The side file as it is written, byte for byte (saves depend on it): "OCXD", version 1, then its one section: tag 0x4C56 ("LV"), 16
  // bytes, 2 entries of {u16 id, u8 level, u32 experience}.
  {
    const std::vector<u8> key_bytes = back.tail_entry(tail_tag::kSideFile);
    unsigned long long key = 0;
    for (size_t i = key_bytes.size(); i-- > 0;) key = key << 8 | key_bytes[i];
    char name[32];
    std::snprintf(name, sizeof name, "%016llx.ocx", key);
    std::ifstream stream(store / name, std::ios::binary);
    const Bytes file((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    const Bytes want = {0x4F, 0x43, 0x58, 0x44, 1, 0, 0, 0, 0x56, 0x4C, 16, 0, 0, 0, 2, 0,
                        0, 0, 12, 0x30, 0x75, 0, 0, 43, 0, 99, 0x2A, 0xD4, 0x1F, 0};
    CHECK(file == want);
  }
  // The block alone (RDE, the PS1 game, no save folder) is a plain save: nobody has a level, and the records are the same.
  set_wide_store({});
  const SaveSlot plain = decode_block(block);
  CHECK(plain.levels.empty());
  CHECK(plain.chars[0].max_hp == back.chars[0].max_hp && plain.head == back.head);
  // A character mods add keeps its level under the id its name has now; a name no mod adds any more loses it.
  const auto names = [](int bob, int alice) {
    return RecordNames{[=](u16 id) { return id == bob ? std::string("bob") : id == alice ? std::string("alice") : std::string(); },
                       [=](std::string_view name) {
                         return name == "bob" && bob ? std::optional<u16>(static_cast<u16>(bob))
                                : name == "alice" && alice ? std::optional<u16>(static_cast<u16>(alice)) : std::nullopt;
                       }};
  };
  set_wide_store(store);
  set_character_names(names(51, 52), 53);
  SaveSlot added;
  added.chars[51].max_hp = 100;
  added.set_level(51, {7, 10000});
  added.set_level(3, {4, 3000});
  const Bytes added_block = encode_block(added);
  CHECK(decode_block(added_block).level(51) == (CharLevel{7, 10000}));
  set_character_names(names(52, 51), 53);
  const SaveSlot swapped = decode_block(added_block);
  CHECK(swapped.level(52) == (CharLevel{7, 10000}) && swapped.level(51) == CharLevel{} && swapped.level(3) == (CharLevel{4, 3000}));
  set_character_names(names(0, 51), 52);
  const SaveSlot gone = decode_block(added_block);
  CHECK(gone.level(51) == CharLevel{} && gone.level(3) == (CharLevel{4, 3000}));
  set_character_names({}, kNumChars);
  set_wide_store({});
  std::error_code ec;
  std::filesystem::remove_all(store, ec);
}

// ------------------------------------------------------------------------------------------------ the session
// Every character record has the 48-cell grid 03FC x3, 03F8, 01F0, 01E0 x3 and growth column 0, and the Lv 99 values of make_member.
void give_every_record_a_grid(data::GameTables& tables) {
  auto& char_set = tables.char_sets["char"];
  const u16 masks[8] = {0x3FC, 0x3FC, 0x3FC, 0x3F8, 0x1F0, 0x1E0, 0x1E0, 0x1E0};
  for (auto& rec : char_set.rec)
    for (int row = 0; row < 8; ++row) {
      rec.raw[static_cast<size_t>(0x30 + 2 * row)] = static_cast<u8>(masks[row]);
      rec.raw[static_cast<size_t>(0x31 + 2 * row)] = static_cast<u8>(masks[row] >> 8);
    }
  for (auto& lv99 : char_set.lv99) lv99 = {850, 88, 78, 95, 25, 52, 43};
}

// A filled save record with make_member's stats, snapshot and pending deltas.
void fill_record(save::SaveChar& rec) {
  rec.max_hp = rec.cur_hp = rec.hp_extra = 50;
  rec.unk_be = 16;
  rec.atk = 9, rec.def = 5, rec.hit = 85, rec.evd = 8, rec.mag = 7, rec.mdef = 7;
  rec.bonus = {9, 20, 85, 0, 5, 12, 8, 8, 7, 1, 7, 0};
}

void test_session() {
  data::GameTables tables = make_tables(1290);
  give_every_record_a_grid(tables);
  tables.growth[1][0] = 0x07;
  tables.growth[2][0] = 0x11;
  tables.growth[3][0] = 0x12;
  ui::MenuRules rules;
  rules.tables = &tables;
  ui::GameState state;
  state.rules = &rules;
  fill_record(state.slot.chars[0]);
  fill_record(state.slot.chars[5]);
  // A character without a level of its own stands at the level of the save's stars with that level's first experience.
  CHECK(state.level(0) == (save::CharLevel{1, 0}));
  CHECK_EQ(state.exp_to_next_level(0), 430);
  state.slot.head[save::head::kStarsTotal] = 20;
  CHECK(state.level(0) == (save::CharLevel{21, 90300}));
  CHECK_EQ(state.exp_to_next_level(0), 9030);
  state.slot.head[save::head::kStarsTotal] = 99;
  CHECK(state.level(0) == (save::CharLevel{99, 2085930}));
  CHECK_EQ(state.exp_to_next_level(0), 0);
  CHECK_EQ(state.level_progress(0), 1000);
  state.slot.head[save::head::kStarsTotal] = 0;
  state.slot.set_level(5, {200, 77});
  CHECK(state.level(5) == (save::CharLevel{99, 77}));
  state.slot.set_level(5, {3, 1500});
  CHECK_EQ(state.exp_to_next_level(5), 1080);
  CHECK_EQ(state.level_progress(5), 162);
  state.slot.levels.clear();

  // A won fight that pays 1290: the party's character rises to level 3, the one outside takes 967 and rises to level 2. Both go into the
  // save with their stats, growth words and the grid cells of their levels; a record that never fought stays as it was. `opened` takes
  // the cells the party's new levels open, counted before the result is written.
  std::array<int, kPcSlots> opened{};
  const auto fight = [&](bool boss, bool on) {
    tables.scenes[0].raw[0x1A] = boss ? 0x80 : 0;
    ScriptedRng rng{ScriptedRng::Fallback::Lo};
    rng.push(0);
    rng.push(100);
    NullBrain brain;
    Battle battle{tables, rng, brain};
    const game::BattleSetup setup = game::battle_setup(tables, state, {0}, 0);
    BattleOptions opt;
    opt.growth = setup.growth;
    opt.bench = setup.bench;
    opt.levels.on = on;
    CHECK(battle.start({game::party_member_from_state(tables, state, 0)}, 0, opt));
    battle.unit_mut(3).hp = 1;
    Command attack;
    attack.kind = Command::Kind::Attack;
    attack.actor = 0;
    attack.chain = {2};
    CHECK(battle.apply(attack) && battle.outcome() == Outcome::Victory);
    opened = game::level_up_cells(state, tables, battle);
    return game::apply_battle_result(state, tables, battle);
  };
  CHECK(!fight(false, true).star_up);
  CHECK(opened == (std::array<int, kPcSlots>{2, 0, 0}));
  CHECK(state.slot.level(0) == (save::CharLevel{3, 1290}));
  CHECK(state.slot.level(5) == (save::CharLevel{2, 967}));
  CHECK(state.slot.level(9) == save::CharLevel{});
  const save::SaveChar& fought = state.slot.chars[0];
  CHECK(fought.max_hp == 80 && fought.atk == 42 && fought.def == 25 && fought.evd == 21 && fought.mag == 9);
  const save::SaveChar& outside = state.slot.chars[5];
  CHECK(outside.max_hp == 77 && outside.atk == 42 && outside.def == 25);
  CHECK(outside.hp_extra == 77 && outside.unk_be == 2 && outside.bonus[0] == 42 && outside.bonus[1] == 0);
  // Level 3 holds the stars 0 .. 2: cells 0x07 and 0x11 (column 7 of rows 0 and 1); level 2 the stars 0 and 1: cell 0x07. Nobody
  // else's grid opens.
  CHECK_EQ(fought.unlocked[0], 0x80);
  CHECK_EQ(fought.unlocked[1], 0x80);
  CHECK_EQ(outside.unlocked[0], 0x80);
  CHECK_EQ(outside.unlocked[1], 0);
  CHECK_EQ(state.slot.chars[9].unlocked[0], 0);
  CHECK_EQ(state.slot.head[save::head::kStarsTotal], 0);
  // The next fight starts from the save: level 3 with 1290, and 1290 more reach level 4 (2580), which opens cell 0x12 (row 1, column 8).
  const PartyMember again = game::party_member_from_state(tables, state, 0);
  CHECK_EQ(again.level, 3);
  CHECK_EQ(again.exp, 1290);
  CHECK(again.snap == again.stat);
  // A boss fight gives its star to the save and opens no cells by it: only the levels do.
  CHECK(fight(true, true).star_up);
  CHECK(opened == (std::array<int, kPcSlots>{1, 0, 0}));
  CHECK_EQ(state.slot.head[save::head::kStarsTotal], 1);
  CHECK_EQ(state.slot.head[save::head::kStarsCurrent], 1);
  CHECK(state.slot.level(0) == (save::CharLevel{4, 2580}));
  CHECK(state.slot.level(5) == (save::CharLevel{3, 1934}));
  CHECK_EQ(state.slot.chars[0].unlocked[1], 0x180);
  CHECK_EQ(state.slot.chars[5].unlocked[1], 0x80);
  CHECK_EQ(state.slot.chars[9].unlocked[0], 0);
  // Off again, a fight leaves the levels as they are and the star growth runs: a star-up opens every record's cells of its stars.
  CHECK(fight(true, false).star_up);
  CHECK(opened == (std::array<int, kPcSlots>{}));
  CHECK(state.slot.level(0) == (save::CharLevel{4, 2580}));
  CHECK(state.slot.level(5) == (save::CharLevel{3, 1934}));
  CHECK_EQ(state.slot.head[save::head::kStarsTotal], 2);
  CHECK_EQ(state.slot.chars[9].unlocked[0], 0x80);
  CHECK_EQ(state.slot.chars[9].unlocked[1], 0x80);
  // New Game+ carries the levels over with the stats. Its star unlocks pass over a record with a level, which keeps the cells of
  // its level: at 4 stars the one without a level also opens cell 0x12, the level 3 one does not.
  state.slot.head[save::head::kStarsTotal] = 4;
  save::SaveSlot next;
  game::ngplus::carry_over(state.slot, next, &tables);
  CHECK(next.level(0) == (save::CharLevel{4, 2580}));
  CHECK(next.level(5) == (save::CharLevel{3, 1934}));
  CHECK(next.level(9) == save::CharLevel{});
  CHECK_EQ(next.chars[5].unlocked[1], 0x80);
  CHECK_EQ(next.chars[9].unlocked[1], 0x180);
  // The real records of a new game start without levels.
  game::newgame::real_records(&tables, next, 1);
  CHECK(next.levels.empty());
}

}  // namespace

// What the engine gives by the stars alone passes over a record with a level. The load-time repair of records behind their star growth
// leaves it alone: it grew by its levels, so the save's stars say nothing about its stats. Without the level the same record is raised.
void test_star_rules() {
  data::GameTables tables = make_tables(900);
  give_every_record_a_grid(tables);
  save::SaveSlot slot;
  slot.head[save::head::kStarsTotal] = 20;
  for (const size_t id : {size_t{0}, size_t{5}}) slot.chars[id].max_hp = slot.chars[id].cur_hp = 10;
  slot.set_level(5, {2, 430});
  CHECK_EQ(game::newgame::repair_missed_star_ups(&tables, slot), 1);
  CHECK(slot.chars[0].max_hp > 10);
  CHECK_EQ(static_cast<int>(slot.chars[5].max_hp), 10);
  CHECK_EQ(static_cast<int>(slot.chars[5].atk), 0);
  slot.levels.clear();
  CHECK_EQ(game::newgame::repair_missed_star_ups(&tables, slot), 1);
  CHECK(slot.chars[5].max_hp > 10);

  // Pip's 99-star sync with his form's Lv 99 record and its full masks waits for the top level.
  save::SaveSlot late;
  late.head[save::head::kStarsTotal] = 99;
  save::SaveChar& pip = late.chars[static_cast<size_t>(game::newgame::kPip)];
  pip.max_hp = pip.cur_hp = 100;
  pip.model_id = 0x2C;
  late.set_level(game::newgame::kPip, {50, 0});
  game::newgame::pip_form_stats(&tables, late);
  game::newgame::pip_form_unlocks(&tables, late);
  CHECK_EQ(static_cast<int>(pip.max_hp), 100);
  CHECK_EQ(static_cast<int>(pip.unlocked[0]), 0);
  late.set_level(game::newgame::kPip, {99, 0});
  game::newgame::pip_form_stats(&tables, late);
  game::newgame::pip_form_unlocks(&tables, late);
  CHECK_EQ(static_cast<int>(pip.max_hp), 850);
  CHECK(pip.unlocked[0] != 0);
}

int main() {
  test_feature();
  test_curve();
  test_off();
  test_level_up();
  test_short_of_a_level();
  test_two_levels();
  test_lv99_limit();
  test_shares();
  test_roll_order();
  test_boss();
  test_top_level();
  test_cheats();
  test_tuning();
  test_undying();
  test_state_hash();
  test_save();
  test_session();
  test_star_rules();
  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("levels: all checks passed\n");
  return 0;
}
