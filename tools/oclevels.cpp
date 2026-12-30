// `opencross oclevels <outdir>`: what the game's fights pay under the classic levels (battle/rules.h), as tables for tuning the
// experience rate against the fights the rooms hold. The game data is found as the game finds it (opencross.ini next to the exe).
//   stars.csv    the star table: per star the normal battles its minor growth takes, the pending tenths and the progress step
//   enemies.csv  every enemy record: name, max HP, the six other stats, gold and innate colour bit
//   chars.csv    every character record: name, the seven stats of its record and its Lv 99 values
//   growth.csv   every character record at every level: the seven stats the level-ups give it, and for comparison what as many
//                star-ups alone give (each the rounded mean of several histories)
//   scenes.csv   every encounter group (scene) that places an enemy: its boss flag, whether its battle script ends the fight on a
//                count, what it pays, its enemies as id:count, and the records among them that the party can never target (they pay
//                nothing)
//   sites.csv    every battle op of every room, one row per battle id: the scene of each of its variants with the variant's odds out
//                of 2550, whether one of them is a boss fight, the least and most experience of the variants and their mean by the
//                odds, and the story values the op's guards allow
//   areas.csv    the story areas in story order with their story values
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "app/data_source.h"
#include "battle/battle.h"
#include "battle/opponents.h"
#include "battle/rng.h"
#include "battle/rules.h"
#include "data/battlefields.h"
#include "data/bestiary.h"
#include "data/tables.h"
#include "game/disc_index.h"
#include "game/room_scan.h"
#include "platform/config.h"
#include "platform/paths.h"
#include "script/script_scan.h"
#include "vfs/vfs.h"

using namespace oc;

namespace {

std::string csv(std::string_view text) {
  if (text.find_first_of(",\"\n") == std::string_view::npos) return std::string(text);
  std::string out = "\"";
  for (char ch : text) out += ch == '"' ? std::string("\"\"") : std::string(1, ch);
  return out + "\"";
}

const char* role_name(script::EntityRole role) {
  switch (role) {
    case script::EntityRole::None: return "-";
    case script::EntityRole::Party: return "party";
    case script::EntityRole::Npc: return "npc";
    case script::EntityRole::Monster: return "monster";
  }
  return "?";
}

bool places(const data::GameTables& tables, const data::SceneRec& rec, int group) {
  return rec.enemy_count(group) != 0 && rec.enemy_id(group) != 0xFF && static_cast<size_t>(rec.enemy_id(group)) < tables.enemies.size();
}

// A record the party can never target in this scene: kept from it and not fought beside.
bool kept_out(const battle::SceneOpponents& fight, int enemy) {
  return std::find(fight.kept.begin(), fight.kept.end(), enemy) != fight.kept.end() &&
         std::find(fight.fought.begin(), fight.fought.end(), enemy) == fight.fought.end();
}

// What a scene pays: every copy of every group it places that the party can fight, less the unit that never dies.
int scene_exp(const data::GameTables& tables, const data::SceneRec& rec, const battle::SceneOpponents& fight, int scene) {
  int exp = 0;
  int slot = battle::kPcSlots;
  for (int group = 0; group < 3; ++group) {
    if (!places(tables, rec, group)) continue;
    const int first = slot;
    slot += rec.enemy_count(group);
    if (kept_out(fight, rec.enemy_id(group))) continue;
    const bool undying = scene == battle::Battle::kUndyingScene && first <= battle::Battle::kUndyingUnit && battle::Battle::kUndyingUnit < slot;
    exp += (rec.enemy_count(group) - (undying ? 1 : 0)) * battle::enemy_exp(tables.enemies[static_cast<size_t>(rec.enemy_id(group))].max_hp());
  }
  return exp;
}

// How often the encounter roll (0 to 2549) picks each variant: band i gives variant 7 - i, a roll outside every band variant 0.
std::array<int, 8> variant_odds(const data::GameTables& tables) {
  constexpr int kRolls = 2550;
  std::array<int, 8> odds{};
  int banded = 0;
  for (size_t i = 0; i < tables.variant_bands.size() && i < 8; ++i) {
    const std::array<u16, 2>& band = tables.variant_bands[i];
    const int width = std::clamp(static_cast<int>(band[1]), 0, kRolls) - std::clamp(static_cast<int>(band[0]), 0, kRolls);
    if (width <= 0) continue;
    odds[7 - i] += width;
    banded += width;
  }
  odds[0] += std::max(0, kRolls - banded);
  return odds;
}

// The stats of a character record at every level from 1 to the top, level 1 first: the mean of `runs` level-up histories, rounded.
std::vector<std::array<int, 7>> level_stats(const data::GameTables& tables, int char_id, battle::Rng& rng, int runs) {
  std::vector<std::array<s64, 7>> sum(static_cast<size_t>(battle::kMaxLevel));
  for (int run = 0; run < runs; ++run) {
    battle::PartyMember member = battle::make_party_member(tables, char_id);
    for (std::array<s64, 7>& row : sum) {
      for (size_t k = 0; k < row.size(); ++k) row[k] += member.stat[k];
      std::array<int, 7> gains{};
      if (member.level < battle::kMaxLevel) battle::level_up(member, tables, rng, gains);
    }
  }
  std::vector<std::array<int, 7>> mean(sum.size());
  for (size_t level = 0; level < sum.size(); ++level)
    for (size_t k = 0; k < mean[level].size(); ++k) mean[level][k] = static_cast<int>((sum[level][k] + runs / 2) / runs);
  return mean;
}

}  // namespace

int oclevels_main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: opencross oclevels <outdir>\n");
    return 2;
  }
  const std::filesystem::path out_dir = argv[1];
  const std::filesystem::path exe = platform::exe_dir();
  platform::Config config;
  config.use_player_defaults();
  config.load(exe / "opencross.ini");
  config.clear_session_toggles();
  vfs::Vfs files;
  if (std::string error; !app::open_game_data(config, exe, files, &error)) {
    std::fprintf(stderr, "oclevels: game data: %s\n", error.c_str());
    return 1;
  }
  data::GameTables tables;
  std::string err;
  if (!tables.load(files, &err)) {
    std::fprintf(stderr, "oclevels: tables: %s\n", err.c_str());
    return 1;
  }
  const game::ScriptScan scan = game::scan_rooms(files);
  game::DiscIndex discs;
  discs.load(files);
  const std::vector<battle::SceneOpponents> fights =
      battle::scene_opponents(tables, [&](int scene) { return files.read(discs.battle_script(1, scene)); });
  std::filesystem::create_directories(out_dir);

  std::ofstream stars(out_dir / "stars.csv", std::ios::binary);
  stars << "star,battles,pending_tenths,step\n";
  for (size_t star = 0; star < tables.star_rows.size(); ++star) {
    const std::array<u8, 4>& row = tables.star_rows[star];
    stars << std::format("{},{},{},{}\n", star, row[0], row[1], row[2] | (row[3] << 8));
  }

  std::ofstream enemies(out_dir / "enemies.csv", std::ios::binary);
  enemies << "enemy,name,max_hp,atk,def,hit,evd,mag,mdef,gold,innate\n";
  for (size_t enemy = 0; enemy < tables.enemies.size(); ++enemy) {
    const data::StatRec& rec = tables.enemies[enemy];
    enemies << std::format("{},{},{},{},{},{},{},{},{},{},{}\n", enemy, csv(tables.enemy_name(static_cast<int>(enemy))), rec.max_hp(), rec.atk(),
                           rec.def(), rec.hit(), rec.evd(), rec.mag(), rec.mdef(), rec.gold(), rec.innate());
  }

  std::ofstream chars(out_dir / "chars.csv", std::ios::binary);
  chars << "char,name,max_hp,atk,def,hit,evd,mag,mdef,lv99_hp,lv99_atk,lv99_def,lv99_hit,lv99_evd,lv99_mag,lv99_mdef,growth_col\n";
  if (tables.char_sets.contains("char")) {
    const data::CharSet& set = tables.chars();
    for (size_t id = 0; id < set.rec.size() && id < set.lv99.size(); ++id) {
      const data::StatRec& rec = set.rec[id];
      const data::Lv99& top = set.lv99[id];
      chars << std::format("{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}\n", id, csv(tables.char_name(static_cast<int>(id))), rec.max_hp(),
                           rec.atk(), rec.def(), rec.hit(), rec.evd(), rec.mag(), rec.mdef(), top.hp, top.atk, top.def, top.hit, top.evd, top.mag,
                           top.mdef, rec.growth_col());
    }
  }

  std::ofstream growth(out_dir / "growth.csv", std::ios::binary);
  growth << "char,name,level,max_hp,atk,def,hit,evd,mag,mdef,star_hp,star_atk,star_def,star_hit,star_evd,star_mag,star_mdef\n";
  if (tables.char_sets.contains("char")) {
    constexpr int kHistories = 32;
    const data::CharSet& set = tables.chars();
    for (size_t id = 0; id < set.rec.size() && id < set.lv99.size(); ++id) {
      const int char_id = static_cast<int>(id);
      const data::StatRec& rec = set.rec[id];
      const std::array<int, 7> base{rec.max_hp(), rec.atk(), rec.def(), rec.hit(), rec.evd(), rec.mag(), rec.mdef()};
      const std::array<int, 7> top = battle::lv99_targets(tables, char_id);
      battle::GameRng rng(0x5EED3000u + static_cast<u32>(id) * 977u, tables.rng_table);
      const std::vector<std::array<int, 7>> levels = level_stats(tables, char_id, rng, kHistories);
      for (size_t level = 0; level < levels.size(); ++level) {
        const std::array<int, 7> stars = battle::typical_star_growth(base, top, static_cast<int>(level), rng, kHistories);
        std::string row = std::format("{},{},{}", id, csv(tables.char_name(char_id)), level + 1);
        for (int value : levels[level]) row += std::format(",{}", value);
        for (int value : stars) row += std::format(",{}", value);
        growth << row << "\n";
      }
    }
  }

  std::ofstream scenes(out_dir / "scenes.csv", std::ios::binary);
  scenes << "scene,boss,counted_end,exp,enemies,kept\n";
  int scene_rows = 0, boss_scenes = 0;
  for (size_t scene = 0; scene < tables.scenes.size() && scene < fights.size(); ++scene) {
    const data::SceneRec& rec = tables.scenes[scene];
    const battle::SceneOpponents& fight = fights[scene];
    std::string list, kept;
    for (int group = 0; group < 3; ++group) {
      if (!places(tables, rec, group)) continue;
      const int enemy = rec.enemy_id(group);
      list += (list.empty() ? "" : "|") + std::format("{}:{}", enemy, rec.enemy_count(group));
    }
    if (list.empty()) continue;
    for (int enemy : fight.kept)
      if (kept_out(fight, enemy)) kept += (kept.empty() ? "" : "|") + std::to_string(enemy);
    ++scene_rows;
    boss_scenes += rec.boss() ? 1 : 0;
    scenes << std::format("{},{},{},{},{},{}\n", scene, rec.boss() ? 1 : 0, fight.counted_end ? 1 : 0, scene_exp(tables, rec, fight, static_cast<int>(scene)), list, kept);
  }

  std::ofstream sites(out_dir / "sites.csv", std::ios::binary);
  sites << "room,area_row,area,entity,role,slot,offset,op,battle_id,scenes,odds,boss,exp_min,exp_mean,exp_max,story_lo,story_hi,conds\n";
  const std::array<int, 8> odds = variant_odds(tables);
  int site_rows = 0, unresolved = 0, failed_rooms = 0;
  for (const game::RoomScan& room : scan.rooms) {
    if (!room.error.empty()) {
      ++failed_rooms;
      continue;
    }
    const char* area = data::area_name(room.stem);
    for (const script::ScanEvent& event : room.scan.events) {
      if (event.kind != script::EventKind::Battle) continue;
      const size_t entity = static_cast<size_t>(event.entity);
      const script::EntityRole role = entity < room.scan.entities.size() ? room.scan.entities[entity].role : script::EntityRole::None;
      const script::StoryRange range = script::story_range(event.conds);
      std::string conds;
      for (const script::Cond& cond : event.conds) conds += (conds.empty() ? "" : " & ") + script::cond_text(cond);
      const std::string head = std::format("{},{},{},{},{},{},{:04X},{:X}", room.stem, data::story_area_of(room.stem), csv(area ? area : ""),
                                           event.entity, role_name(role), event.slot, event.offset, event.op);
      const std::string tail = std::format("{},{},{}", range.lo, range.hi == 0x7FFF ? std::string() : std::to_string(range.hi), csv(conds));
      if (event.values.empty()) {
        ++unresolved;
        sites << std::format("{},,,,,,,,{}\n", head, tail);
        continue;
      }
      for (int battle_id : event.values) {
        std::string list, odds_list;
        bool boss = false;
        int least = 0, most = 0, count = 0;
        s64 weighted = 0, weight = 0;
        const int variants = battle_id >= 0x200 ? 1 : 8;
        for (int variant = 0; variant < variants; ++variant) {
          const int scene = tables.scene_for(battle_id, variant);
          const int share = variants == 1 ? 2550 : odds[static_cast<size_t>(variant)];
          const bool held = scene >= 0 && static_cast<size_t>(scene) < tables.scenes.size() && static_cast<size_t>(scene) < fights.size();
          list += (list.empty() ? "" : "|") + std::to_string(held ? scene : -1);
          odds_list += (odds_list.empty() ? "" : "|") + std::to_string(share);
          if (!held) continue;
          const data::SceneRec& rec = tables.scenes[static_cast<size_t>(scene)];
          const int exp = scene_exp(tables, rec, fights[static_cast<size_t>(scene)], scene);
          boss = boss || rec.boss();
          least = count ? std::min(least, exp) : exp;
          most = std::max(most, exp);
          weighted += static_cast<s64>(exp) * share;
          weight += share;
          ++count;
        }
        ++site_rows;
        const s64 mean = weight ? weighted / weight : 0;
        sites << std::format("{},{},{},{},{},{},{},{},{}\n", head, battle_id, list, odds_list, boss ? 1 : 0, least, mean, most, tail);
      }
    }
  }

  std::ofstream areas(out_dir / "areas.csv", std::ios::binary);
  areas << "row,key,story\n";
  const auto story_areas = data::story_areas();
  for (size_t row = 0; row < story_areas.size(); ++row) areas << std::format("{},{},{}\n", row, story_areas[row].key, story_areas[row].story);

  std::printf("oclevels: %zu rooms (%d unread), %d battle sites (%d unresolved), %d scenes (%d boss) -> %s\n", scan.rooms.size(), failed_rooms,
              site_rows, unresolved, scene_rows, boss_scenes, out_dir.string().c_str());
  return 0;
}
