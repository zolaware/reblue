/**
 * @file    engine/game/state_commands.cpp
 * @brief   Console commands under the bd scope for the engine state. A bare
 *          noun reads, a set_ prefix writes.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/kernel/title_runtime.h>
#include <rex/string/text.h>

#include "core/cvar_table.h"

#include <rex/string/text.h>

#include "core/logging.h"
#include "core/parse.h"
#include "engine/battle/battle_camera_task.h"
#include "engine/battle/battle_task.h"
#include "engine/chara/field_player_entity.h"
#include "engine/chara/stat_breakdown.h"
#include "engine/cutscene/sofdec_player.h"
#include "engine/db/game_tables.h"
#include "engine/game/game.h"
#include "engine/game/game_task.h"
#include "engine/game/sequence_control.h"
#include "engine/graphics/effect_names.h"
#include "engine/iss/iss_event.h"
#include "engine/save/item_save_data.h"
#include "engine/save/play_record.h"
#include "engine/script/imp_item_skill.h"
#include "engine/script/script_man_task.h"
#include "engine/settings/game_options.h"

using bd::engine::Game;
using bd::engine::StepPhase;

namespace {

std::optional<std::vector<long>> ParseInts(std::string_view args) {
  std::vector<long> out;
  for (const std::string_view token :
       rex::string::utf8_split(args, " \t", true)) {
    const auto v = bd::ParseNumber<long>(token);
    if (!v)
      return std::nullopt;
    out.push_back(*v);
  }
  return out;
}

// " [poison, petrify]", or empty when nothing is set.
std::string StatusNames(u32 flags) {
  std::string out;
  const auto status = static_cast<bd::engine::CharaStatus>(flags);
  for (const auto bit : bd::engine::kCharaStatusBits) {
    if (!rex::HasFlags(status, bit))
      continue;
    out += out.empty() ? " [" : ", ";
    out += bd::engine::ToString(bit);
  }
  if (!out.empty())
    out += ']';
  return out;
}

} // namespace

rex::Result<void> bd::commands::GameMode(std::string_view) {
  const auto &g = Game::Get();
  if (!g.IsReady()) {
    REXBD_WARN("game engine memory unavailable");
    return rex::Ok();
  }
  // SceneState() is kSceneStateNone off-field. Printing the raw u32 there
  // reads as 4294967295, so name the absence instead.
  const auto scene = g.ScriptManTask();
  const std::string sceneState =
      scene ? std::to_string(scene.SceneState()) : "none";
  REXBD_INFO("game mode={} fieldActive={} fieldState={} inBattle={} "
          "loading={} mindows={}",
          bd::engine::ToString(g.Mode()), g.FieldGameplayActive(),
          sceneState, static_cast<bool>(g.BattleCameraTask()),
          g.IsLoading(), g.MindowsPanelActive());
  const auto script = g.ScriptManTask().Script();
  REXBD_INFO(
      "game stage cat={} combined={} (area {} sub {}) module=0x{:08X}",
      script.Category(), script.CombinedNum(), script.Area(), script.Sub(),
      g.SequenceControl().CurrentModuleAddress());
  REXBD_INFO("game eventScene={} sofdecMovie={}",
          bd::engine::IssEvent::LiveCount() > 0,
          bd::engine::SofdecPlayer::Playing());
  return rex::Ok();
}


rex::Result<void> bd::commands::GameStage(std::string_view) {
  const auto script = Game::Get().ScriptManTask().Script();
  if (!script) {
    REXBD_WARN("game no stage (not in field)");
    return rex::Ok();
  }
  REXBD_INFO("game stage {} category={} combinedNum={} area={} sub={}",
          script.Name(), script.Category(), script.CombinedNum(),
          script.Area(), script.Sub());
  return rex::Ok();
}


rex::Result<void> bd::commands::GameCutscene(std::string_view) {
  const auto event = Game::Get().IssEvent();
  const auto movie = Game::Get().SofdecPlayer();
  if (event) {
    const std::string prefix = event.Prefix();
    REXBD_INFO("game event scene {}{:03d}_evt_{:02d} (id {}) task=0x{:08X} "
            "live={}",
            prefix.empty() ? "??" : prefix.c_str(), event.EventNumber(),
            event.SceneNumber(), event.EventId(), event.Address(),
            bd::engine::IssEvent::LiveCount());
  } else {
    REXBD_INFO("game event scene: none");
  }
  REXBD_INFO("game sofdec movie: {} (status {})",
          movie ? "playing" : "none", movie.Status());
  return rex::Ok();
}


rex::Result<void> bd::commands::GameLanguage(std::string_view) {
  const auto lang = Game::Get().Language();
  if (!lang) {
    REXBD_WARN("game bd_boot.ini languages not parsed yet");
    return rex::Ok();
  }
  std::string available;
  for (u32 i = 0; i < bd::engine::kLocaleCount; ++i) {
    const bd::engine::Locale l{i};
    if (!lang.IsAvailable(l))
      continue;
    if (!available.empty())
      available += ' ';
    available += l.Code();
  }
  REXBD_INFO("game languages available: {}", available);
  REXBD_INFO("game default={} ({}) current={} ({})", lang.Default().Code(),
          lang.Default().Name(), lang.Current().Code(),
          lang.Current().Name());
  return rex::Ok();
}


rex::Result<void> bd::commands::GameParty(std::string_view) {
  const auto entity = Game::Get().FieldPlayerEntity();
  const auto party = entity.Party();
  if (!party) {
    REXBD_WARN("game no party (no field player entity)");
    return rex::Ok();
  }
  REXBD_INFO(
      "game active party: {} member(s), {} participating, leader slot {}",
      party.Size(), entity.ActiveCount(),
      entity.Leader().Chara().SlotId());
  for (const auto &member : party) {
    const auto c = member.Chara();
    REXBD_INFO("game  slot {} lv {} exp {} HP {}/{} MP {}/{}{}", c.SlotId(),
            c.Level(), c.Exp(), c.HP(), c.MaxHP(), c.MP(), c.MaxMP(),
            c.IsAlive() ? "" : " [KO]");
  }
  return rex::Ok();
}


rex::Result<void> bd::commands::GameRoster(std::string_view) {
  const auto roster = Game::Get().FieldPlayerEntity().Roster();
  if (!roster) {
    REXBD_WARN("game no roster");
    return rex::Ok();
  }
  REXBD_INFO("game roster: {} member(s), unlockedSlots=0x{:X}",
          roster.Size(), Game::Get().GameTask().UnlockedSlots());
  for (const auto &member : roster) {
    const auto c = member.Chara();
    REXBD_INFO("game  slot {} flags=0x{:X}{}", c.SlotId(), c.StatusFlags(),
            StatusNames(c.StatusFlags()));
  }
  return rex::Ok();
}


rex::Result<void> bd::commands::GameEffects(std::string_view args) {
  const auto party = Game::Get().FieldPlayerEntity().Party();
  if (!party) {
    REXBD_WARN("effects no party (no field player entity)");
    return rex::Ok();
  }
  const auto idx = ParseInts(args);
  if (!idx) {
    REXBD_WARN("effects usage: game_effects [activeIndex]");
    return rex::Ok();
  }
  const size_t want = idx->empty() ? 0 : static_cast<size_t>((*idx)[0]);
  if (want >= party.Size()) {
    REXBD_WARN("effects no party member at index {}", want);
    return rex::Ok();
  }
  const auto c = party.At(want).Chara();
  const u32 flags = c.StatusFlags();
  REXBD_INFO("effects slot {} HP {}/{} status=0x{:X}{}", c.SlotId(), c.HP(),
          c.MaxHP(), flags, StatusNames(flags));
  REXBD_INFO("effects paralyzeTurns={} stunTurns={}", c.ParalyzeTurns(),
          c.StunTurns());
  const auto passive = c.PassiveEffects();
  REXBD_INFO("effects passive n={}", passive.size());
  for (const auto &e : passive)
    REXBD_INFO("effects   type={} value={}", e.type, e.value);
  const auto timed = c.TimedEffects();
  REXBD_INFO("effects timed n={}", timed.size());
  for (const auto &e : timed)
    REXBD_INFO("effects   type={} value={} extra={}", e.type, e.value,
            e.extra);
  return rex::Ok();
}


rex::Result<void> bd::commands::GameTableName(std::string_view args) {
  const auto idx = ParseInts(args);
  if (!idx || idx->empty()) {
    REXBD_WARN("tables usage: game_tablename <id>");
    return rex::Ok();
  }
  const u32 id = static_cast<u32>((*idx)[0]);
  const auto &t = bd::engine::GameTables::Get();
  REXBD_INFO("tables id {} item    rec=0x{:X} name=\"{}\"", id,
          bd::engine::GameTables::ItemTable().Get(id).Address(),
          t.ItemName(id));
  REXBD_INFO("tables id {} skill   rec=0x{:X} name=\"{}\"", id,
          t.SkillRecord(id), t.SkillName(id));
  return rex::Ok();
}


rex::Result<void> bd::commands::GameStats(std::string_view args) {
  const auto party = Game::Get().FieldPlayerEntity().Party();
  if (!party) {
    REXBD_WARN("stats no party (no field player entity)");
    return rex::Ok();
  }
  const auto idx = ParseInts(args);
  if (!idx) {
    REXBD_WARN("stats usage: game_stats [activeIndex]");
    return rex::Ok();
  }
  const size_t want = idx->empty() ? 0 : static_cast<size_t>((*idx)[0]);
  if (want >= party.Size()) {
    REXBD_WARN("stats no party member at index {}", want);
    return rex::Ok();
  }
  const auto c = party.At(want).Chara();
  const auto b = bd::engine::StatBreakdown::For(c);
  if (!b) {
    REXBD_WARN("stats breakdown unavailable for slot {}", c.SlotId());
    return rex::Ok();
  }
  REXBD_INFO("stats slot {} lv {} newTables={} classGate={} slots={}",
          c.SlotId(), c.Level(), b.UsesNewTables(), b.ClassBonusActive(),
          b.SlotCount());
  for (const auto &s : b.Contributions()) {
    const u32 withActive = s.base + s.classActive + s.permanent;
    const u32 withBest = s.base + s.classBest + s.permanent;
    const char *verdict = s.final == withActive ? "active"
                          : s.final == withBest ? "best"
                                                : "MISMATCH";
    REXBD_INFO("stats   {:<12} final={:<6} base={:<6} clsAct={:<6} "
            "clsBest={:<6} perm={:<6} -> {} (act={} best={}) winner={}",
            s.name, s.final, s.base, s.classActive, s.classBest,
            s.permanent, verdict, withActive, withBest,
            s.winner ? bd::engine::ToString(*s.winner) : "-");
  }
  for (const auto &it : b.Items())
    REXBD_INFO("stats   acc{} id={} \"{}\"", it.slotIndex, it.itemId,
            it.name);
  for (const auto &s : b.Skills()) {
    const char *label = bd::engine::EffectTypeLabel(s.effectType);
    REXBD_INFO("stats   slot{} class={} rank={} \"{}\" type={} ({}) value={}",
            s.slotIndex,
            s.sourceClass ? bd::engine::ToString(*s.sourceClass) : "-",
            s.rank, s.name, s.effectType, label ? label : "unnamed",
            s.value);
  }
  return rex::Ok();
}


rex::Result<void> bd::commands::GameCharacter(std::string_view args) {
  const auto parsed = ParseInts(args);
  if (!parsed || parsed->empty()) {
    REXBD_WARN("game usage: game_character <activeIndex>");
    return rex::Ok();
  }
  const auto &ints = *parsed;
  // Clamping a negative index to 0 would answer with the leader under the
  // wrong label, so reject it the way the index walk used to.
  if (ints[0] < 0) {
    REXBD_WARN("game no active character at index {}", ints[0]);
    return rex::Ok();
  }
  const size_t idx = static_cast<size_t>(ints[0]);
  const auto c = Game::Get().FieldPlayerEntity().Party().At(idx).Chara();
  if (!c) {
    REXBD_WARN("game no active character at index {}", idx);
    return rex::Ok();
  }
  const auto s = c.Stats();
  const auto active = c.ActiveClass();
  REXBD_INFO("game character[{}] slot {} lv {} exp {} HP {}/{} MP {}/{}{}",
          idx, c.SlotId(), c.Level(), c.Exp(), c.HP(), c.MaxHP(), c.MP(),
          c.MaxMP(), StatusNames(c.StatusFlags()));
  REXBD_INFO("game  atk {} def {} hit {} matk {} mdef {} agi {}", s.attack,
          s.defense, s.hitRate, s.magicAttack, s.magicDefense, s.agility);
  REXBD_INFO("game  activeClass={} unlocked=0x{:X}",
          active ? bd::engine::ToString(*active) : "none",
          c.UnlockedClasses());
  for (u32 i = 0; i < bd::engine::kCharaClassCount; ++i) {
    const auto job = static_cast<bd::engine::CharaClass>(i);
    if (!c.IsClassUnlocked(job))
      continue;
    REXBD_INFO("game  {} rank {} sp {}", bd::engine::ToString(job),
            c.ClassRank(job), c.ClassSP(job));
  }
  return rex::Ok();
}


rex::Result<void> bd::commands::GameGold(std::string_view) {
  const auto items = Game::Get().ItemSaveData();
  if (!items) {
    REXBD_WARN("game no item save data");
    return rex::Ok();
  }
  REXBD_INFO("game gold: {}", items.Gold());
  return rex::Ok();
}


rex::Result<void> bd::commands::GameInventory(std::string_view) {
  const auto items = Game::Get().ItemSaveData();
  if (!items) {
    REXBD_WARN("game no item save data");
    return rex::Ok();
  }
  REXBD_INFO("game inventory: {} non-empty slot(s), gold {}",
          items.UsedCount(), items.Gold());
  for (size_t i = 0; i < items.SlotCount(); ++i) {
    const auto it = items.At(i);
    if (it.id == 0)
      continue;
    REXBD_INFO("game  slot {} item {} x{}", i, it.id, it.count);
  }
  return rex::Ok();
}


rex::Result<void> bd::commands::GameBattle(std::string_view) {
  const auto &g = Game::Get();
  const auto battle = g.BattleTask();
  REXBD_INFO("game inBattle={} party={} enemies={}",
          static_cast<bool>(g.BattleCameraTask()),
          g.FieldPlayerEntity().Party().Size(), battle.EnemyCount());
  // Absent counters and zeroed counters are different answers, and the
  // record separates them.
  const auto record = g.PlayRecord();
  if (record)
    REXBD_INFO("game battlesWon={} escapes={} surroundWins={}",
            record.BattlesWon(), record.Escapes(), record.SurroundWins());
  else
    REXBD_WARN("game battle stats unavailable");
  if (!battle) {
    REXBD_INFO("game phase/enemies require battle-manager root capture");
    return rex::Ok();
  }
  REXBD_INFO(
      "game phase={} sub={} step={} loaded={} combined={} actor=0x{:08X}",
      battle.Phase(), battle.SubPhase(), battle.ActionStep(),
      battle.ResourcesLoaded(), battle.CombinedNum(),
      battle.CurrentActor().Address());
  for (size_t i = 0; i < battle.EnemyCount(); ++i) {
    const auto task = battle.EnemyAt(i);
    const auto e = task.Chara();
    REXBD_INFO("game  enemy type {} HP {}/{}{}", task.TypeId(), e.HP(),
            e.MaxHP(), e.IsAlive() ? "" : " [dead]");
  }
  return rex::Ok();
}


// ---- setters (verified-safe writes) ----

rex::Result<void> bd::commands::GameSetHP(std::string_view args) {
  const auto parsed = ParseInts(args);
  if (!parsed || parsed->size() < 2 || (*parsed)[0] < 0 || (*parsed)[1] < 0) {
    REXBD_WARN("game usage: game_set_hp <activeIndex> <value>");
    return rex::Ok();
  }
  const long index = (*parsed)[0];
  const u32 value = static_cast<u32>((*parsed)[1]);
  Game::Get().PostTask(
      [index, value] {
        const auto party = Game::Get().FieldPlayerEntity().Party();
        auto c = party.At(static_cast<size_t>(index)).Chara();
        if (!c) {
          REXBD_WARN("game no active member at index {}", index);
          return;
        }
        const u32 before = c.HP();
        if (!c.SetHP(value)) {
          REXBD_WARN("game write failed");
          return;
        }
        REXBD_INFO("game character[{}] HP {} -> {} (max {})", index, before,
                   c.HP(), c.MaxHP());
      },
      StepPhase::Before);
  return rex::Ok();
}


rex::Result<void> bd::commands::GameSetMP(std::string_view args) {
  const auto parsed = ParseInts(args);
  if (!parsed || parsed->size() < 2 || (*parsed)[0] < 0 || (*parsed)[1] < 0) {
    REXBD_WARN("game usage: game_set_mp <activeIndex> <value>");
    return rex::Ok();
  }
  const long index = (*parsed)[0];
  const u32 value = static_cast<u32>((*parsed)[1]);
  Game::Get().PostTask(
      [index, value] {
        const auto party = Game::Get().FieldPlayerEntity().Party();
        auto c = party.At(static_cast<size_t>(index)).Chara();
        if (!c) {
          REXBD_WARN("game no active member at index {}", index);
          return;
        }
        const u32 before = c.MP();
        if (!c.SetMP(value)) {
          REXBD_WARN("game write failed");
          return;
        }
        REXBD_INFO("game character[{}] MP {} -> {} (max {})", index, before,
                   c.MP(), c.MaxMP());
      },
      StepPhase::Before);
  return rex::Ok();
}


rex::Result<void> bd::commands::GameSetGold(std::string_view args) {
  const auto parsed = ParseInts(args);
  if (!parsed || parsed->empty() || (*parsed)[0] < 0) {
    REXBD_WARN("game usage: game_set_gold <value>");
    return rex::Ok();
  }
  const u32 value = static_cast<u32>((*parsed)[0]);
  Game::Get().PostTask(
      [value] {
        auto items = Game::Get().ItemSaveData();
        const u32 before = items.Gold();
        if (!items.SetGold(value)) {
          REXBD_WARN("game no item save data");
          return;
        }
        REXBD_INFO("game gold {} -> {}", before, items.Gold());
      },
      StepPhase::Before);
  return rex::Ok();
}


rex::Result<void> bd::commands::GameSetItem(std::string_view args) {
  const auto parsed = ParseInts(args);
  if (!parsed || parsed->size() < 3 || (*parsed)[0] < 0 || (*parsed)[1] < 0 ||
      (*parsed)[2] < 0) {
    REXBD_WARN("game usage: game_set_item <slot> <itemId> <qty>");
    return rex::Ok();
  }
  const long slot = (*parsed)[0];
  const u32 itemId = static_cast<u32>((*parsed)[1]);
  const u32 qty = static_cast<u32>((*parsed)[2]);
  Game::Get().PostTask(
      [slot, itemId, qty] {
        auto items = Game::Get().ItemSaveData();
        if (!items.SetAt(static_cast<size_t>(slot), itemId, qty)) {
          REXBD_WARN("game write failed (bad slot or no item save data)");
          return;
        }
        REXBD_INFO("game slot {} = item {} x{}", slot, itemId, qty);
      },
      StepPhase::Before);
  return rex::Ok();
}


rex::Result<void> bd::commands::GameOptionsDump(std::string_view) {
  const rex::kernel::TitleRuntime *title = REX_RUNTIME();
  if (!title || !title->IsRunning()) {
    REXBD_WARN("game config globals unavailable");
    return rex::Ok();
  }
  using bd::engine::Option;
  const auto &o = bd::engine::GameOptions::Get();
  REXBD_INFO("game msg_speed={} msg_size={} voice_type={} ruby={} "
          "subtitles={}",
          o.Value<Option::MsgSpeed>(), o.Value<Option::MsgSize>(),
          o.Value<Option::VoiceType>(), o.Value<Option::Ruby>(),
          o.Value<Option::Subtitles>());
  REXBD_INFO("game audio_hints={} battle_hints={} skip_events={} camera={} "
          "target_first={}",
          o.Value<Option::AudioHints>(), o.Value<Option::BattleHints>(),
          o.Value<Option::SkipEvents>(), o.Value<Option::Camera>(),
          o.Value<Option::TargetFirst>());
  REXBD_INFO("game music={:.2f} se={:.2f} brightness={:.2f} pos_x={:.2f} "
          "pos_y={:.2f}",
          o.Value<Option::MusicVolume>(), o.Value<Option::SeVolume>(),
          o.Value<Option::Brightness>(), o.Value<Option::ScreenPosX>(),
          o.Value<Option::ScreenPosY>());
  return rex::Ok();
}

rex::Result<void> bd::commands::TablesReload(std::string_view) {
  if (!bd::cvars::Get().devmode.Get()) {
    REXBD_WARN("tables_reload needs devmode");
    return rex::Ok();
  }
  bd::engine::ImpItemSkill::ReloadTables();
  return rex::Ok();
}

rex::Result<void> bd::commands::StageWarp(std::string_view args) {
  if (!bd::cvars::Get().devmode.Get()) {
    REXBD_WARN("stage_warp needs devmode");
    return rex::Ok();
  }

  constexpr const char *kUsage =
      "usage: stage_warp <stem> <spawn>. stem is bgNN_NN, dgNN_NN or biNNxNN, "
      "spawn is an entry id";

  args = rex::string::Trim(args);
  const size_t split = args.find_first_of(" \t");
  if (split == std::string_view::npos) {
    REXBD_WARN("{}", kUsage);
    return rex::Ok();
  }
  const std::string_view stem = args.substr(0, split);
  const std::string_view spawnText = rex::string::Trim(args.substr(split));

  u32 spawn = 0;
  const auto [end, ec] = std::from_chars(
      spawnText.data(), spawnText.data() + spawnText.size(), spawn);
  if (ec != std::errc() || end != spawnText.data() + spawnText.size()) {
    REXBD_WARN("{}", kUsage);
    return rex::Ok();
  }

  bd::engine::ScriptManTask::RequestWarp(stem, spawn);
  return rex::Ok();
}
