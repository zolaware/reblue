/**
 * @file    engine/lua/lua_mods.cpp
 * @brief   The Lua scripts of every enabled mod, and the engine events
 *          delivered to them.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/lua/lua_mods.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <optional>
#include <string_view>
#include <system_error>
#include <type_traits>

#include <rex/platform/file.h>
#include <rex/string/text.h>

#include "core/logging.h"
#include "core/parse.h"
#include "core/memory_helpers.h"
#include "engine/battle/battle_task.h"
#include "engine/frame_clock.h"
#include "engine/chara/field_player_entity.h"
#include "engine/db/game_tables.h"
#include "engine/game.h"
#include "engine/gmk/gimmicks.h"
#include "engine/lua/lua_docs.h"
#include "engine/lua/lua_events.h"
#include "engine/lua/lua_mod.h"
#include "engine/lua/lua_models.h"
#include "engine/lua/lua_runner.h"
#include "engine/lua/lua_script_op.h"
#include "engine/lua/lua_state.h"
#include "engine/lua/lua_map.h"
#include "engine/chara/player.h"
#include "engine/chara/ply_task.h"
#include "engine/save/save.h"
#include "engine/script/imp_item_skill.h"
#include "engine/script/scene_file.h"
#include "engine/script/script.h"
#include "engine/script/script_man_task.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

constexpr const char *kScratchName = "scratch";
constexpr const char *kScriptsFolder = "scripts";
constexpr const char *kDocsFolder = "docs";
constexpr const char *kExecOwner = "exec";

// The owner of the techniques the dev panel gives, apart from the mod folder so
// that loading the mod again keeps them.
constexpr const char *kGiveOwner = "dev_panel_give";
constexpr u64 kApplyStepLimit = 20000;
constexpr u32 kHeldMapTicks = 600;
constexpr const char *kPanelManifest =
    "[mod]\n"
    "name = \"dev_panel\"\n"
    "description = \"Techniques made in the dev panel, one file for each id "
    "in lua/skills\"\n";
constexpr const char *kPanelMainHeader =
    "-- Written by the dev panel. It requires every file of lua/skills.\n";

std::optional<u32> SkillFileId(const std::filesystem::path &path) {
  if (path.extension() != ".lua")
    return std::nullopt;
  return ParseNumber<u32>(rex::string::PathToUTF8(path.stem()));
}

u32 PanelRowOf(const PanelFile &file) {
  if (file.capture && file.capture->definition &&
      !file.capture->definition->row.key.empty())
    return GameTables::Get()
        .FindSessionNumber(ModTable::kSkill, file.capture->definition->row)
        .value_or(0);
  return file.id;
}

std::filesystem::path PanelRoot() {
  return vfs::VFS::Get().Paths().Mods() /
         std::filesystem::path(std::string(LuaMods::kPanelFolder));
}

const MirrorCollection *BrowsableNamed(std::string_view name) {
  for (const MirrorCollection *collection : LuaMods::Collections())
    if (collection->Lua() == name)
      return collection;
  return nullptr;
}

std::string FieldLabel(const MirrorCollection &collection,
                       const MirrorField &field, u32 value, u32 row) {
  if (collection.Lua() == GameTables::EffectTable().Lua()) {
    if (field.lua == "engine_type")
      return EngineEffectTypeLabel(value);
    if (field.lua == "engine_param") {
      const MirrorField *type = collection.Type().Field("engine_type");
      const auto *stored =
          type ? mem::try_at<const be_i32>(row + type->offset) : nullptr;
      if (stored)
        return EngineEffectParamLabel(
            static_cast<u32>(static_cast<i32>(*stored)), value);
      return {};
    }
  }
  return field.set ? field.set->Label(value) : std::string();
}

std::string OwnerOf(const std::filesystem::path &path) {
  std::error_code ec;
  std::filesystem::path normal = std::filesystem::weakly_canonical(path, ec);
  if (ec)
    normal = path.lexically_normal();
  return normal.generic_string();
}

constexpr size_t kModIdMax = 48;

bool IsModIdChar(char c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

bool IsModId(std::string_view id) { return GameTables::IsKeyText(id); }

std::string FolderModId(std::string_view folder) {
  std::string id = rex::string::utf8_lower_ascii(folder);
  for (char &c : id)
    if (!IsModIdChar(c))
      c = '_';
  if (id.size() > kModIdMax)
    id.resize(kModIdMax);
  return id;
}

// Filled in when the package is enabled and carries lua/main.lua or a script
// file for a scene.
std::optional<LuaModInfo> ScriptedMod(const vfs::ModPackage &pkg,
                                      const std::filesystem::path &modsRoot) {
  if (!pkg.enabled)
    return std::nullopt;
  LuaModInfo info;
  info.luaRoot = modsRoot / pkg.folder / "lua";
  info.sceneScripts = LuaMod::FindSceneScripts(modsRoot / pkg.folder);
  std::error_code ec;
  if (info.sceneScripts.empty() &&
      !std::filesystem::is_regular_file(info.luaRoot / "main.lua", ec))
    return std::nullopt;
  if (!pkg.id.empty() && !IsModId(pkg.id)) {
    REXBD_ERROR("lua [{}] not loaded: the id '{}' in mod.toml is not 1 to 48 "
                "lowercase letters, digits and underscores",
                pkg.folder, pkg.id);
    return std::nullopt;
  }
  info.id = pkg.id.empty() ? FolderModId(pkg.folder) : pkg.id;
  info.folder = pkg.folder;
  info.name = pkg.name.empty() ? pkg.folder : pkg.name;
  info.version = pkg.version;
  return info;
}

} // namespace

LuaMods::LuaMods() = default;
LuaMods::~LuaMods() = default;

// Never destroyed. Closing a state runs script finalizers, and at static
// destruction the log they print to may already be gone.
LuaMods &LuaMods::Get() {
  static LuaMods *instance = new LuaMods;
  return *instance;
}

template <class... E> void LuaMods::SubscribeAll(EventList<E...>) {
  (Events::Subscribe<E>([this](const E &e) {
    if constexpr (std::is_same_v<E, PostMapLoaded>) {
      DeliverLoaded(e.script);
    } else if constexpr (std::is_same_v<E, PreMapUnloaded>) {
      DeliverUnloaded(e.script);
    } else {
      if (mods_.empty() && !scratch_)
        return;
      Forward(E::kName, [&e](lua_State *L) { return PushArguments(L, e); });
    }
  }),
   ...);
}

// The bus has no unsubscribe and scripts reload, so the subscriptions are made
// once here and each forwards to whatever is loaded when it fires.
void LuaMods::Init() {
  LuaRunner::Get().Init();
  SubscribeAll(AllEvents{});
  LuaModels::Get().Init();
  Events::Subscribe<PreMapUnloaded>(
      [this](const PreMapUnloaded &e) { DropMap(e.script); });
  Events::Subscribe<TablesReloaded>([this](const TablesReloaded &) {
    for (const std::string_view name :
         {GameTables::SkillTable().Lua(), GameTables::ItemTable().Lua(),
          GameTables::EffectTable().Lua()})
      RequestBrowse(name);
    REXBD_DEBUG("tables_reload: queued dev panel snapshots for skill, item and "
                "effect");
  });
}

void LuaMods::Reset() {
  // The runner lets go of its dialog and list reference once the states are
  // closed, so no coroutine is closed on a live state, and before the mods are
  // freed.
  for (const auto &mod : mods_)
    mod->Discard();
  if (scratch_)
    scratch_->Discard();
  LuaRunner::Get().ResetHostState();
  mods_.clear();
  scratch_.reset();
  loaded_revision_ = 0;

  loaded_.clear();
  heldLoaded_.reset();
  heldScript_ = Script();
  heldTicks_ = 0;
  hookMap_.reset();

  save_session_ = SaveSession{};
  save_phase_ = SavePhase::kNone;
  save_task_ = 0;

  {
    std::scoped_lock lock(mutex_);
    status_.clear();
  }
  SetBrowsing(false);
  apply_ = ApplyState{};
  panel_stale_ = false;
  panel_captures_.clear();

  ResetScriptOp();
  LuaEntries::Get().Reset();
  LuaModels::Get().Reset();
  ModRowSwap::Get().Reset();
}

void LuaMods::Forward(
    std::string_view event, const std::function<i32(lua_State *)> &fill,
    const std::function<void(lua_State *)> &after,
    const std::function<std::optional<std::string>(lua_State *)> &result) {
  if (save_phase_ == SavePhase::kRestoring)
    return;
  for (const auto &mod : mods_)
    if (mod->Dispatch(event, fill, after, result))
      return;
  if (scratch_)
    scratch_->Dispatch(event, fill, after, result);
}

void LuaMods::ForwardMap(std::string_view event, u32 script,
                         const std::function<i32(lua_State *)> &fill) {
  const std::optional<u32> previous = hookMap_;
  hookMap_ = script;
  Forward(event, fill);
  hookMap_ = previous;
}

Script LuaMods::MapScript() const {
  if (hookMap_)
    return Script(*hookMap_);
  return Game::Get().ScriptManTask().Script();
}

void LuaMods::DeliverLoaded(const Script &script) {
  if (save_phase_ == SavePhase::kRestoring || (mods_.empty() && !scratch_))
    return;
  const bool otherLoaded = std::any_of(
      loaded_.begin(), loaded_.end(),
      [&script](const LoadedMap &m) { return m.script != script.Address(); });
  if (!otherLoaded) {
    ReleaseLoaded(script);
    return;
  }
  heldLoaded_ = script.Address();
  heldScript_ = script;
  heldTicks_ = 0;
}

void LuaMods::ReleaseLoaded(const Script &held) {
  const Script script = held;
  heldLoaded_.reset();
  heldScript_ = Script();
  heldTicks_ = 0;
  Gimmicks::Get().Build(script);
  ForwardMap(PostMapLoaded::kName, script.Address(), [&script](lua_State *L) {
    return PushArguments(L, PostMapLoaded{script});
  });
  std::erase_if(loaded_, [&script](const LoadedMap &m) {
    return m.script == script.Address();
  });
  loaded_.push_back({.script = script.Address(),
                     .task = script,
                     .name = script.Name(),
                     .category = script.Category(),
                     .area = script.Area(),
                     .sub = script.Sub(),
                     .displayName = script.DisplayName()});
}

void LuaMods::DeliverUnloaded(const Script &script) {
  if (heldLoaded_ && *heldLoaded_ == script.Address()) {
    heldLoaded_.reset();
    heldScript_ = Script();
    heldTicks_ = 0;
    return;
  }
  const auto it = std::find_if(
      loaded_.begin(), loaded_.end(),
      [&script](const LoadedMap &m) { return m.script == script.Address(); });
  if (it != loaded_.end()) {
    const LoadedMap map = *it;
    loaded_.erase(it);
    ForwardMap(PreMapUnloaded::kName, map.script,
               [&map](lua_State *L) { return PushMapTable(L, map); });
  }
  if (heldLoaded_)
    ReleaseLoaded(heldScript_);
}

void LuaMods::StepHeldMap() {
  if (!heldLoaded_)
    return;
  const Script head = Game::Get().ScriptManTask().Script();
  if (head && head.Address() == *heldLoaded_) {
    ReleaseLoaded(heldScript_);
    return;
  }
  if (++heldTicks_ < kHeldMapTicks)
    return;
  REXBD_WARN("lua: {} of {} held {} ticks for an unload that did not come",
             PostMapLoaded::kName, heldScript_.Name(), kHeldMapTicks);
  ReleaseLoaded(heldScript_);
}

bool LuaMods::HasHandlers(std::string_view event) const {
  if (scratch_ && scratch_->HandlerCount(event) != 0)
    return true;
  return std::any_of(mods_.begin(), mods_.end(), [&](const auto &mod) {
    return mod->HandlerCount(event) != 0;
  });
}

void LuaMods::RunMapInit(const Script &script, bool rebind) {
  const std::string folder = script.SceneFolder();
  const std::string stem = script.SceneStem();
  const std::optional<u32> previous = hookMap_;
  hookMap_ = script.Address();
  for (const auto &mod : mods_)
    mod->RunMapInit(script, folder, stem, rebind);
  hookMap_ = previous;
}

std::optional<size_t> LuaMods::ListPosition(std::string_view folder) {
  const vfs::ModCatalog &catalog = vfs::VFS::Get().Mods();
  size_t position = 0;
  for (size_t i = 0; i < catalog.Count(); ++i) {
    if (!catalog.IsEnabled(i))
      continue;
    if (catalog.At(i).folder == folder)
      return position;
    ++position;
  }
  return std::nullopt;
}

bool LuaMods::HasMapInit() const {
  return std::any_of(mods_.begin(), mods_.end(), [](const auto &mod) {
    return mod->HandlerCount(kLuaPreMapLoadedEvent) != 0;
  });
}

bool LuaMods::HasSceneScript(const Script &script) const {
  if (mods_.empty())
    return false;
  const std::string folder = script.SceneFolder();
  const std::string stem = script.SceneStem();
  if (stem.empty())
    return false;
  return std::any_of(mods_.begin(), mods_.end(), [&](const auto &mod) {
    return mod->HasSceneScript(folder, stem);
  });
}

void LuaMods::RebindLoadedMap() {
  const ScriptManTask sm = Game::Get().ScriptManTask();
  const Script script = sm ? sm.Script() : Script();
  if (!script || LuaEntries::Get().Defined(script).empty())
    return;
  LuaEntries::Get().Rebind(script);
}

void LuaMods::DropMap(const Script &script) {
  LuaRunner::Get().OnScriptGone(script);
  for (const auto &mod : mods_)
    mod->DropEntries(script);
  LuaEntries::Get().Drop(script);
}

void LuaMods::DropEntry(const Script &script, u32 entryId) {
  for (const auto &mod : mods_)
    mod->RemoveEntry(script, entryId);
}

LuaMod *LuaMods::EntryOwner(const Script &script, u32 entryId) const {
  for (const auto &mod : mods_)
    if (mod->HasEntry(script, entryId))
      return mod.get();
  return nullptr;
}

void LuaMods::LoadAll() {
  std::map<std::string, toml::table, std::less<>> carried;
  for (const auto &mod : mods_)
    carried.emplace(mod->Info().folder, CarriedSaveData(*mod));
  mods_.clear();

  auto &vfs = vfs::VFS::Get();
  const auto &catalog = vfs.Mods();
  const auto &modsRoot = vfs.Paths().Mods();
  std::vector<LuaModInfo> infos;
  for (size_t i = 0; i < catalog.Count(); ++i)
    if (auto info = ScriptedMod(catalog.At(i), modsRoot))
      infos.push_back(std::move(*info));

  std::map<std::string, std::string, std::less<>> holders;
  std::erase_if(infos, [&holders](const LuaModInfo &info) {
    const auto [held, added] = holders.emplace(info.id, info.folder);
    if (!added)
      REXBD_ERROR("lua [{}] not loaded: the mod in '{}' has the id '{}'",
                  info.folder, held->second, info.id);
    return !added;
  });

  for (LuaModInfo &info : infos) {
    const auto kept = carried.find(info.folder);
    const toml::table &data = kept != carried.end()
                                  ? kept->second
                                  : SessionSaveData(info.id);
    auto mod = std::make_unique<LuaMod>(std::move(info));
    mod->Load(data);
    mods_.push_back(std::move(mod));
  }

  if (!mods_.empty())
    REXBD_INFO("lua loaded {} mod(s)", mods_.size());
}

void LuaMods::ReloadOne(const std::string &folder) {
  auto &vfs = vfs::VFS::Get();
  const auto &catalog = vfs.Mods();
  std::optional<LuaModInfo> info;
  for (size_t i = 0; i < catalog.Count() && !info; ++i)
    if (catalog.At(i).folder == folder)
      info = ScriptedMod(catalog.At(i), vfs.Paths().Mods());

  const auto it =
      std::find_if(mods_.begin(), mods_.end(), [&](const auto &mod) {
        return mod->Info().folder == folder;
      });

  if (it == mods_.end()) {
    // Scripts were added to a mod that had none, and only the catalog knows
    // where it sits in the order.
    if (info)
      LoadAll();
    else
      REXBD_WARN("lua no loaded mod named '{}'", folder);
    return;
  }

  if (!info) {
    mods_.erase(it);
    REXBD_INFO("lua [{}] no longer has scripts", folder);
    return;
  }

  if (info->id != (*it)->Info().id) {
    LoadAll();
    return;
  }

  const toml::table data = CarriedSaveData(**it);
  *it = std::make_unique<LuaMod>(std::move(*info));
  (*it)->Load(data);
  REXBD_INFO("lua [{}] reloaded", folder);
}

toml::table LuaMods::CarriedSaveData(const LuaMod &mod) const {
  const LuaModInfo &info = mod.Info();
  if (!mod.Failed()) {
    std::string error;
    if (std::optional<toml::table> data = mod.SaveData(error))
      return std::move(*data);
    REXBD_ERROR("lua [{}] save table starts over from the save: {}",
                info.folder, error);
  }
  return SessionSaveData(info.id);
}

const toml::table &LuaMods::SessionSaveData(std::string_view id) const {
  static const toml::table empty;
  const auto it = save_session_.sections.find(id);
  return it != save_session_.sections.end() ? it->second.data : empty;
}

void LuaMods::CaptureSaveData() {
  for (const auto &mod : mods_)
    mod->Dispatch(kLuaPreSaveWrittenEvent, [](lua_State *) { return 0; });
  for (const auto &mod : mods_) {
    if (mod->Failed())
      continue;
    const LuaModInfo &info = mod->Info();
    std::string error;
    std::optional<toml::table> data = mod->SaveData(error);
    if (!data) {
      REXBD_ERROR("lua [{}] save table not captured, the last capture is "
                  "kept: {}",
                  info.folder, error);
      continue;
    }
    SaveStore::Get().SetCaptured(info.id,
                                 {.version = info.version, .data = std::move(*data)});
  }
}

const SaveSession *LuaMods::Session() const {
  return save_phase_ == SavePhase::kInPlay ? &save_session_ : nullptr;
}

void LuaMods::UnloadAllMaps() {
  if (save_phase_ == SavePhase::kInPlay)
    for (auto it = loaded_.rbegin(); it != loaded_.rend(); ++it) {
      const LoadedMap &map = *it;
      ForwardMap(PreMapUnloaded::kName, 0,
                 [&map](lua_State *L) { return PushMapTable(L, map); });
    }
  const std::vector<LoadedMap> maps = std::move(loaded_);
  loaded_.clear();
  const bool held = heldLoaded_.has_value();
  const Script heldTask = heldScript_;
  heldLoaded_.reset();
  heldScript_ = Script();
  heldTicks_ = 0;
  for (const LoadedMap &map : maps)
    DropMap(map.task);
  if (held)
    DropMap(heldTask);
}

void LuaMods::OpenSaveSession() {
  UnloadAllMaps();
  if (save_phase_ == SavePhase::kInPlay)
    Forward(kLuaPreSaveUnloadedEvent, [](lua_State *) { return 0; });
  save_phase_ = SavePhase::kRestoring;
  save_task_ = 0;
}

void LuaMods::BeginSaveSession(u32 task) {
  if (save_task_ == task)
    return;
  save_task_ = task;
  save_phase_ = SavePhase::kRestoring;
  save_session_ = SaveStore::Get().BeginSession();
  ModRowSwap::Get().Inject(save_session_);
}

SaveLoaded LuaMods::EndSaveSession() {
  // ImpItemSkill fills the skill table and effect pool during Init.
  for (const auto &mod : mods_)
    mod->SetSaveData(SessionSaveData(mod->Info().id));
  ModRowSwap::Get().Clean();
  save_phase_ = SavePhase::kInPlay;
  return SaveLoaded{save_session_.start};
}

void LuaMods::CloseSaveSession(u32 task) {
  if (task != save_task_)
    return;
  UnloadAllMaps();
  if (save_phase_ == SavePhase::kInPlay)
    Forward(kLuaPreSaveUnloadedEvent, [](lua_State *) { return 0; });
  save_phase_ = SavePhase::kNone;
  save_task_ = 0;
}

const LuaModInfo *LuaMods::InfoById(std::string_view id) const {
  for (const auto &mod : mods_)
    if (!mod->Failed() && mod->Info().id == id)
      return &mod->Info();
  return nullptr;
}

const LuaModInfo *LuaMods::InfoByFolder(std::string_view folder) const {
  for (const auto &mod : mods_)
    if (!mod->Failed() && mod->Info().folder == folder)
      return &mod->Info();
  return nullptr;
}

std::vector<const LuaModInfo *> LuaMods::LoadedInfos() const {
  std::vector<const LuaModInfo *> infos;
  for (const auto &mod : mods_)
    if (!mod->Failed())
      infos.push_back(&mod->Info());
  return infos;
}

LuaMod *LuaMods::Scratch() {
  if (scratch_ && !scratch_->Failed())
    return scratch_.get();
  LuaModInfo info;
  info.folder = kScratchName;
  info.name = kScratchName;
  info.luaRoot = ScriptsFolder();
  scratch_ = std::make_unique<LuaMod>(std::move(info));
  if (!scratch_->Init()) {
    scratch_.reset();
    return nullptr;
  }
  return scratch_.get();
}

std::filesystem::path LuaMods::ScriptsFolder() {
  return vfs::VFS::Get().Paths().Mods().parent_path() / kScriptsFolder;
}

std::filesystem::path LuaMods::ScratchPath(const std::string &text) const {
  std::filesystem::path path(text);
  if (path.is_relative())
    path = ScriptsFolder() / path;
  return path;
}

void LuaMods::RunScratch(const ScratchJob &job) {
  if (job.kind == ScratchJob::Kind::Reset) {
    scratch_.reset();
    REXBD_INFO("lua [{}] state cleared", kScratchName);
    return;
  }
  if (job.kind == ScratchJob::Kind::Stop) {
    if (scratch_)
      scratch_->RemoveOwned(OwnerOf(ScratchPath(job.text)));
    REXBD_INFO("lua [{}] stopped {}", kScratchName, job.text);
    return;
  }
  LuaMod *mod = Scratch();
  if (!mod)
    return;
  if (job.kind == ScratchJob::Kind::Exec) {
    mod->Run(job.text, "=lua_exec", kExecOwner);
    return;
  }
  const std::filesystem::path path = ScratchPath(job.text);
  const std::string owner = OwnerOf(path);
  mod->RemoveOwned(owner);
  mod->RunPath(path, owner);
}

void LuaMods::Step() {
  GameTables::Get().ResolvePending();

  const u64 revision = vfs::VFS::Get().Mods().Revision();
  const bool changed = revision != loaded_revision_;
  if (changed) {
    loaded_revision_ = revision;
    LoadAll();
    AfterLoad();
  }

  const bool anyState = !mods_.empty() || scratch_;
  const bool tick = TickDue();
  if (tick)
    StepHeldMap();
  if (tick && anyState) {
    const u64 count = TickCount();
    Forward(kLuaTickEvent,
            [count](lua_State *L) { return PushTickArguments(L, count); });
    for (const auto &mod : mods_)
      mod->StepTimers();
    if (scratch_)
      scratch_->StepTimers();
  }

  if (tick && anyState)
    PublishStatus();

  ServeBrowse();
  StepPanel();
}

std::span<const MirrorCollection *const> LuaMods::Collections() {
  static const std::array<const MirrorCollection *, 11> collections{
      &GameTables::ItemTable(),    &GameTables::SkillTable(),
      &GameTables::EffectTable(),  &Player::AbilityTable(),
      &Player::ClassTable(),       &ScriptManTask::EnemyZako(),
      &ScriptManTask::EnemyBoss(), &GameTables::IdChrTable(),
      &GameTables::IdChrModel(),   &GameTables::NamelistChr(),
      &GameTables::BGMTable(),
  };
  return collections;
}

std::span<const EnumSet *const> LuaMods::EnumSets() {
  static constexpr std::array<const EnumSet *, 54> sets{
      &kSideSet,        &kAttributeSet,  &kGameModeSet,   &kCommandSet,
      &kUsableSet,      &kTargetSideSet, &kTargetShapeSet, &kReachSet,
      &kEffectStatusSet, &kEffectStateSet, &kClassSet,    &kEffectTypeSet,
      &kEffectModeSet,  &kBattleFlagSet, &kRemovesSet,    &kSwapSet,
      &kRemovalSet,     &kRowSet,        &kCounterSet,    &kRaceSet,
      &kAttackKindSet,  &kAreaModeSet,   &kSkillFlagSet,  &kTranceSet,
      &kDowbleSet,      &kProtectionSet, &kCautionSet,    &kInvalidSet,
      &kScriptLabelSet, &kScriptCommandSet, &kScriptPlaceSet, &kMotionSet,
      &kScriptHitSet,   &kScriptQuakeSet, &kScriptPostEffectSet, &kFaceSet,
      &kScriptCameraSet, &kScriptNodeSet, &kScriptVibrationSet,
      &kAbilityCodeSet, &kEntityTypeSet, &kEnemySet,
      &kItemSet,        &kCharaSet,      &kSaveStartSet,  &kSaveStatusSet,
      &kBattlePhaseSet, &kBattleResultSet, &kGlowSet, &kPopupColorSet,
      &kPopupPlateSet, &kItemSourceSet, &kItemCategorySet, &kSearchKindSet,
  };
  return sets;
}

const std::vector<std::string_view> &LuaMods::BrowseNames() {
  static const std::vector<std::string_view> names = [] {
    std::vector<std::string_view> out;
    for (const MirrorCollection *collection : Collections())
      out.push_back(collection->Lua());
    return out;
  }();
  return names;
}

void LuaMods::RequestBrowse(std::string_view collection) {
  Game::Get().PostTask(
      [this, name = std::string(collection)] { TakeBrowse(name, CurrentMap()); },
      StepPhase::After);
}

std::string LuaMods::CurrentMap() const {
  const ScriptManTask sm = Game::Get().ScriptManTask();
  const Script script = sm ? sm.Script() : Script();
  return script ? script.Name() : std::string();
}

bool LuaMods::PanelOpen() const { return browsing_; }

std::shared_ptr<const BrowseSnapshot>
LuaMods::Browse(std::string_view collection) const {
  std::scoped_lock lock(mutex_);
  const auto it = browse_.find(collection);
  return it == browse_.end() ? nullptr : it->second;
}

void LuaMods::SetBrowsing(bool on) {
  {
    std::scoped_lock lock(mutex_);
    browsing_ = on;
    if (!on) {
      browse_.clear();
      panel_.reset();
    }
  }
  ImpItemSkill::WatchTablesReload(on);
}

void LuaMods::TakeBrowse(std::string_view name, const std::string &map) {
  const MirrorCollection *found = BrowsableNamed(name);
  if (!found)
    return;
  const MirrorCollection &collection = *found;

  auto snapshot = std::make_shared<BrowseSnapshot>();
  snapshot->collection = std::string(collection.Lua());
  snapshot->map = map;
  snapshot->nameField = std::string(collection.NameField());
  snapshot->textKeyed = collection.TextKeyed();
  snapshot->tableSize = collection.Size();
  snapshot->rows = collection.Snapshot(&FieldLabel);

  std::vector<u32> added;
  std::vector<u32> changed;
  if (collection.Lua() == GameTables::SkillTable().Lua()) {
    added = GameTables::Get().AddedSkillIds();
    changed = GameTables::Get().UpdatedSkillIds();
    snapshot->knowsAdded = true;
  } else if (collection.Lua() == GameTables::EffectTable().Lua()) {
    added = GameTables::Get().AddedEffectIds();
    changed = GameTables::Get().UpdatedEffectIds();
    snapshot->knowsAdded = true;
  } else if (collection.Lua() == GameTables::ItemTable().Lua()) {
    changed = GameTables::Get().UpdatedItemIds();
    snapshot->knowsAdded = true;
  }
  for (MirrorRow &row : snapshot->rows) {
    row.added = std::binary_search(added.begin(), added.end(), row.id);
    row.changed = std::binary_search(changed.begin(), changed.end(), row.id);
  }

  std::scoped_lock lock(mutex_);
  if (!browsing_)
    return;
  snapshot->serial = ++browse_serial_;
  const std::string key = snapshot->collection;
  browse_[key] = std::move(snapshot);
}

void LuaMods::ServeBrowse() {
  if (!browsing_)
    return;
  std::vector<std::string> wanted;
  std::vector<std::shared_ptr<const BrowseSnapshot>> held;
  {
    std::scoped_lock lock(mutex_);
    if (browsing_)
      for (const auto &entry : browse_)
        held.push_back(entry.second);
  }
  if (held.empty())
    return;

  const std::string map = CurrentMap();
  for (const auto &snapshot : held) {
    const MirrorCollection *collection = BrowsableNamed(snapshot->collection);
    if (collection && (snapshot->map != map ||
                       snapshot->tableSize != collection->Size()))
      wanted.push_back(snapshot->collection);
  }

  std::sort(wanted.begin(), wanted.end());
  wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
  for (const std::string &name : wanted)
    TakeBrowse(name, map);
}

u64 LuaMods::NextPanelJob() {
  std::scoped_lock lock(mutex_);
  return ++panel_job_;
}

void LuaMods::RunPanelJob(PanelJob job) {
  if (!PanelOpen())
    return;
  if (apply_.phase != ApplyPhase::kIdle) {
    Game::Get().PostTask(
        [this, job = std::move(job)]() mutable { RunPanelJob(std::move(job)); },
        StepPhase::After);
    return;
  }
  BeginPanelJob(job);
}

u64 LuaMods::RequestPanelSave(PanelSave edit, bool apply) {
  const u64 id = NextPanelJob();
  Game::Get().PostTask(
      [this, job = PanelJob{id, std::move(edit), apply}]() mutable {
        RunPanelJob(std::move(job));
      },
      StepPhase::After);
  return id;
}

void LuaMods::RequestPanelFiles() {
  Game::Get().PostTask(
      [this] {
        if (!PanelOpen())
          return;
        std::vector<PanelFile> read = ReadPanelFiles();
        PublishPanel([&](PanelSnapshot &snapshot) {
          snapshot.files = std::move(read);
          snapshot.filesRead = true;
        });
      },
      StepPhase::After);
}

void LuaMods::RequestPanelCheck(u64 serial, u32 id, std::string text) {
  Game::Get().PostTask(
      [this, serial, id, text = std::move(text)] {
        if (!PanelOpen())
          return;
        PanelCheck check;
        check.serial = serial;
        check.issues = CaptureSkill(id, text).issues;
        PublishPanel(
            [&](PanelSnapshot &snapshot) { snapshot.check = std::move(check); });
      },
      StepPhase::After);
}

void LuaMods::RequestPanelCopy(u64 serial, u32 id) {
  Game::Get().PostTask(
      [this, serial, id] {
        if (!PanelOpen())
          return;
        PanelCopy result;
        result.serial = serial;
        result.id = id;
        result.copy = GameTables::Get().CopySkill(id);
        PublishPanel(
            [&](PanelSnapshot &snapshot) { snapshot.copy = std::move(result); });
      },
      StepPhase::After);
}

void LuaMods::RequestPanelChoices(std::string_view key) {
  Game::Get().PostTask(
      [this, key = std::string(key)] {
        if (PanelOpen())
          ChoosePanel(key);
      },
      StepPhase::After);
}

u64 LuaMods::RequestPanelGive(u32 slot, u32 skill) {
  const u64 id = NextPanelJob();
  Game::Get().PostTask(
      [this, give = PanelGive{id, slot, skill}] {
        if (PanelOpen())
          GivePanel(give);
      },
      StepPhase::After);
  return id;
}

std::shared_ptr<const PanelSnapshot> LuaMods::Panel() const {
  std::scoped_lock lock(mutex_);
  return panel_;
}

void LuaMods::PublishPanel(const std::function<void(PanelSnapshot &)> &change) {
  std::scoped_lock lock(mutex_);
  if (!browsing_)
    return;
  auto next = panel_ ? std::make_shared<PanelSnapshot>(*panel_)
                     : std::make_shared<PanelSnapshot>();
  change(*next);
  next->serial = ++panel_revision_;
  panel_ = std::move(next);
}

bool LuaMods::WritePanelFile(const PanelSave &edit, std::string &error) {
  namespace fs = std::filesystem;
  const fs::path root = PanelRoot();
  const fs::path skills = root / "lua" / "skills";
  std::error_code ec;
  fs::create_directories(skills, ec);
  if (ec) {
    error = std::format("could not create {}: {}",
                        rex::string::PathToUTF8(skills), ec.message());
    return false;
  }
  const fs::path manifest = root / "mod.toml";
  if (!fs::exists(manifest, ec)) {
    const auto written =
        rex::platform::WriteHostFile(manifest, std::string_view(kPanelManifest));
    if (!written) {
      error = std::format("could not write {}: {}",
                          rex::string::PathToUTF8(manifest),
                          written.error().GetDescription());
      return false;
    }
  }

  const fs::path file = skills / (std::to_string(edit.id) + ".lua");
  if (edit.remove) {
    fs::remove(file, ec);
    if (ec) {
      error = std::format("could not delete {}: {}",
                          rex::string::PathToUTF8(file), ec.message());
      return false;
    }
  } else if (const auto written =
                 rex::platform::WriteHostFile(file, std::string_view(edit.text));
             !written) {
    error = std::format("could not write {}: {}",
                        rex::string::PathToUTF8(file),
                        written.error().GetDescription());
    return false;
  }

  std::vector<u32> ids;
  for (const fs::directory_entry &entry : fs::directory_iterator(skills, ec))
    if (const std::optional<u32> id = SkillFileId(entry.path()))
      ids.push_back(*id);
  std::sort(ids.begin(), ids.end());
  std::string mainText = kPanelMainHeader;
  for (const u32 id : ids)
    mainText += std::format("require(\"skills.{}\")\n", id);
  const fs::path mainPath = root / "lua" / "main.lua";
  if (const auto written =
          rex::platform::WriteHostFile(mainPath, std::string_view(mainText));
      !written) {
    error = std::format("could not write {}: {}",
                        rex::string::PathToUTF8(mainPath),
                        written.error().GetDescription());
    return false;
  }
  return true;
}

std::vector<PanelFile> LuaMods::ReadPanelFiles() {
  namespace fs = std::filesystem;
  std::vector<PanelFile> files;
  std::map<u32, PanelCapture> captures;
  std::error_code ec;
  for (const fs::directory_entry &entry :
       fs::directory_iterator(PanelRoot() / "lua" / "skills", ec)) {
    const std::optional<u32> id = SkillFileId(entry.path());
    if (!id)
      continue;
    PanelFile file;
    file.id = *id;
    const auto bytes = rex::platform::ReadHostFile(entry.path());
    if (bytes)
      file.text = LuaMod::ModText(*bytes);
    else
      REXBD_WARN("lua could not read {}: {}",
                 rex::string::PathToUTF8(entry.path()),
                 bytes.error().GetDescription());
    const size_t hash = std::hash<std::string>{}(file.text);
    const auto known = panel_captures_.find(file.id);
    PanelCapture capture;
    if (known != panel_captures_.end() && known->second.textHash == hash)
      capture = known->second;
    else
      capture = {hash, std::make_shared<const SkillCapture>(
                           CaptureSkill(file.id, file.text))};
    file.capture = capture.capture;
    file.row = PanelRowOf(file);
    captures[file.id] = std::move(capture);
    files.push_back(std::move(file));
  }
  panel_captures_ = std::move(captures);
  std::sort(files.begin(), files.end(),
            [](const PanelFile &a, const PanelFile &b) { return a.id < b.id; });
  return files;
}

void LuaMods::FinishPanelJob(PanelOutcome outcome, std::string text) {
  const u64 job = apply_.job;
  apply_ = {};
  PublishPanel([&](PanelSnapshot &snapshot) {
    for (PanelFile &file : snapshot.files)
      file.row = PanelRowOf(file);
    snapshot.result = {job, outcome, std::move(text)};
  });
}

void LuaMods::BeginPanelJob(const PanelJob &job) {
  apply_ = {};
  apply_.job = job.id;
  PublishPanel([&](PanelSnapshot &snapshot) {
    snapshot.result = {job.id, PanelOutcome::kRunning, {}};
  });

  std::string error;
  if (!WritePanelFile(job.edit, error)) {
    FinishPanelJob(PanelOutcome::kFailed, error);
    return;
  }
  std::vector<PanelFile> files = ReadPanelFiles();
  PublishPanel([&](PanelSnapshot &snapshot) {
    snapshot.files = std::move(files);
    snapshot.filesRead = true;
  });

  const std::string what =
      job.edit.remove ? std::format("deleted {}.lua", job.edit.id)
                      : std::format("saved {}.lua", job.edit.id);
  if (!job.apply) {
    FinishPanelJob(PanelOutcome::kDone, what);
    return;
  }
  const std::string blocker = ImpItemSkill::TablesReloadBlocker();
  if (!blocker.empty()) {
    FinishPanelJob(PanelOutcome::kRefused,
                   std::format("{}, not applied: {}", what, blocker));
    return;
  }

  vfs::ModCatalog &catalog = vfs::VFS::Get().Mods();
  if (!catalog.IsEnabled(kPanelFolder))
    catalog.Enable(kPanelFolder);
  RequestReload(kPanelFolder);
  apply_.phase = ApplyPhase::kReloading;
}

void LuaMods::StepApply() {
  if (++apply_.steps > kApplyStepLimit) {
    FinishPanelJob(PanelOutcome::kFailed,
                   "the tables did not report back, see the log");
    return;
  }
  if (apply_.phase == ApplyPhase::kReloading) {
    const auto mod =
        std::find_if(mods_.begin(), mods_.end(), [](const auto &loaded) {
          return loaded->Info().folder == kPanelFolder;
        });
    if (mod == mods_.end() || (*mod)->Failed()) {
      FinishPanelJob(PanelOutcome::kFailed,
                     "the dev_panel mod did not load, see the log");
      return;
    }
    apply_.reload = ImpItemSkill::ReloadTables();
    apply_.phase = ApplyPhase::kRebuilding;
    return;
  }

  const ImpItemSkill::TablesReloadOutcome outcome =
      ImpItemSkill::TablesReload(apply_.reload);
  using State = ImpItemSkill::TablesReloadOutcome::State;
  switch (outcome.state) {
  case State::Idle:
  case State::Running:
    return;
  case State::Applied:
    FinishPanelJob(PanelOutcome::kDone, outcome.text);
    return;
  case State::Refused:
    FinishPanelJob(PanelOutcome::kRefused, outcome.text);
    return;
  case State::Failed:
    FinishPanelJob(PanelOutcome::kFailed, outcome.text);
    return;
  }
}

void LuaMods::CheckCaptured(SkillCapture &capture) {
  if (!capture.definition)
    return;
  GameTables &tables = GameTables::Get();
  const std::string owner(kPanelFolder);
  const SkillDefinition &definition = *capture.definition;
  std::vector<u32> pending;
  for (const auto &[position, effect] : capture.inlineEffects) {
    if (position < definition.effects.size())
      pending.push_back(definition.effects[position]);
    if (const std::optional<SkillRefusal> refused =
            tables.CheckEffect(owner, effect))
      capture.issues.push_back(
          {std::format("effects.{}.{}", position + 1, refused->field),
           refused->message});
  }
  if (const std::optional<SkillRefusal> refused =
          tables.CheckSkill(owner, definition, pending))
    capture.issues.push_back({refused->field, refused->message});
}

SkillCapture LuaMods::CaptureSkill(u32 id, const std::string &text) const {
  LuaModInfo info;
  info.id = std::string(kPanelFolder);
  info.folder = std::string(kPanelFolder);
  info.name = info.folder;
  info.luaRoot = PanelRoot() / "lua";
  LuaMod state(std::move(info));
  std::vector<SkillCapture> calls;
  std::string error;
  const bool ran =
      state.InitCapture(calls) &&
      state.Capture(text, std::format("@{}/lua/skills/{}.lua", kPanelFolder, id),
                    error);

  SkillCapture capture;
  if (calls.size() == 1)
    capture = std::move(calls.front());
  if (!ran)
    capture.issues.push_back(
        {{}, error.empty() ? std::string("the Lua state could not be opened")
                           : error});
  if (calls.size() > 1 || (calls.empty() && ran))
    capture.issues.push_back(
        {{}, std::format("a dev panel skill file makes one {} call, this one "
                         "makes {}",
                         SkillCall(), calls.size())});
  if (capture.issues.empty())
    CheckCaptured(capture);
  return capture;
}

void LuaMods::ChoosePanel(const std::string &key) {
  GameTables &tables = GameTables::Get();
  const std::shared_ptr<const PanelSnapshot> now = Panel();
  auto next = now && now->choices ? std::make_shared<PanelChoices>(*now->choices)
                                  : std::make_shared<PanelChoices>();
  const bool have = now && now->choices &&
                    (key == "cues" ? !now->choices->cues.empty()
                                   : now->choices->numbers.contains(key));
  if (have)
    return;
  constexpr std::string_view kScriptKey = "script:";
  constexpr std::string_view kScriptOfKey = "script_of:";
  const auto idOf = [](std::string_view text) {
    return ParseNumber<u32>(text);
  };
  if (key == "cues") {
    next->cues = tables.CueNames();
  } else if (key.starts_with("sub:") && key.size() == 5) {
    next->numbers[key] = tables.EffectNumbers(key.substr(4));
  } else if (key.starts_with(kScriptKey)) {
    const std::string_view rest =
        std::string_view(key).substr(kScriptKey.size());
    const size_t colon = rest.find(':');
    std::optional<u32> tested;
    if (colon != std::string_view::npos) {
      tested = idOf(rest.substr(colon + 1));
      if (!tested)
        return;
    }
    next->numbers[key] =
        tables.ScriptEffectNumbers(rest.substr(0, colon), tested);
  } else if (key.starts_with(kScriptOfKey)) {
    const std::optional<u32> id =
        idOf(std::string_view(key).substr(kScriptOfKey.size()));
    if (!id)
      return;
    const std::string script = tables.StockScript(*id);
    next->numbers[key] = script.empty()
                             ? std::vector<u32>()
                             : tables.ScriptEffectNumbers(script, *id);
  } else {
    return;
  }
  PublishPanel([&](PanelSnapshot &snapshot) { snapshot.choices = next; });
}

void LuaMods::GivePanel(const PanelGive &give) {
  Player member;
  const FieldPlayerEntity entity = Game::Get().FieldPlayerEntity();
  if (entity)
    member = entity.PartyMember(give.slot);

  PanelResult result{give.id, PanelOutcome::kRefused,
                     "that member is not in the party"};
  if (member) {
    const SkillGrantResult granted = member.AddSkill(give.skill, kGiveOwner);
    if (granted == SkillGrantResult::kNotInTable) {
      result = {give.id, PanelOutcome::kFailed,
                "the skill joins the skill table at the next load from the "
                "title"};
    } else if (granted == SkillGrantResult::kUndefined) {
      result = {give.id, PanelOutcome::kFailed,
                "no stock row or mod defines the skill"};
    } else if (granted == SkillGrantResult::kGranted) {
      const std::vector<Chara::EffectEntry> passives = member.PassiveEffects();
      const bool listed = std::any_of(
          passives.begin(), passives.end(),
          [&give](const Chara::EffectEntry &e) { return e.value == give.skill; });
      result = {give.id, PanelOutcome::kDone,
                listed ? "granted, and the member's passive list holds it"
                       : "granted, but the member's passive list does not "
                         "hold it yet"};
    }
  }
  PublishPanel([&](PanelSnapshot &snapshot) { snapshot.give = result; });
}

void LuaMods::StepPanel() {
  if (!PanelOpen())
    return;

  if (panel_stale_) {
    panel_stale_ = false;
    panel_captures_.clear();
    PublishPanel([](PanelSnapshot &snapshot) { snapshot.choices.reset(); });
  }

  std::string blocker = ImpItemSkill::TablesReloadBlocker();
  std::vector<PanelMember> members;
  const FieldPlayerEntity entity = Game::Get().FieldPlayerEntity();
  if (entity)
    for (const PlyTask &task : entity.Party()) {
      const Player player = task.Chara();
      if (!player)
        continue;
      const std::optional<std::string> name = player.DisplayName();
      members.push_back(
          {player.SlotId(),
           name ? *name : std::format("slot {}", player.SlotId())});
    }
  const std::shared_ptr<const PanelSnapshot> now = Panel();
  if (!now || now->blocker != blocker || now->members != members)
    PublishPanel([&](PanelSnapshot &snapshot) {
      snapshot.blocker = std::move(blocker);
      snapshot.members = std::move(members);
    });

  if (apply_.phase != ApplyPhase::kIdle)
    StepApply();
}

void LuaMods::PublishStatus() {
  std::vector<LuaModStatus> status;
  status.reserve(mods_.size() + 1);
  const auto append = [&](const LuaMod &mod) {
    LuaModStatus s;
    s.folder = mod.Info().folder;
    s.failed = mod.Failed();
    s.memoryBytes = mod.MemoryBytes();
    for (const LuaHook &hook : LuaHooks())
      if (const size_t n = mod.HandlerCount(hook.name))
        s.handlers.emplace_back(std::string(hook.name), n);
    status.push_back(std::move(s));
  };
  for (const auto &mod : mods_)
    append(*mod);
  if (scratch_)
    append(*scratch_);

  std::scoped_lock lock(mutex_);
  status_ = std::move(status);
}

void LuaMods::RequestReload(std::string_view folder) {
  Game::Get().PostTask(
      [this, folder = std::string(folder)] { ReloadNow(folder); },
      StepPhase::After);
}

void LuaMods::ReloadNow(const std::string &folder) {
  if (folder.empty()) {
    scratch_.reset();
    loaded_revision_ = vfs::VFS::Get().Mods().Revision();
    LoadAll();
  } else {
    ReloadOne(folder);
  }
  AfterLoad();
}

void LuaMods::AfterLoad() {
  RebindLoadedMap();
  panel_stale_ = true;
  PublishStatus();
}

void LuaMods::QueueScratch(ScratchJob::Kind kind, std::string_view text) {
  Game::Get().PostTask(
      [this, job = ScratchJob{kind, std::string(text)}] {
        RunScratch(job);
        PublishStatus();
      },
      StepPhase::After);
}

void LuaMods::RequestScratchRun(std::string_view path) {
  QueueScratch(ScratchJob::Kind::Run, path);
}

void LuaMods::RequestScratchExec(std::string_view code) {
  QueueScratch(ScratchJob::Kind::Exec, code);
}

void LuaMods::RequestScratchReset() {
  QueueScratch(ScratchJob::Kind::Reset, {});
}

void LuaMods::RequestScratchStop(std::string_view path) {
  QueueScratch(ScratchJob::Kind::Stop, path);
}

void LuaMods::RequestDocs(std::string_view folder) {
  Game::Get().PostTask(
      [path = std::string(folder)] {
        const std::filesystem::path out =
            path.empty() ? ScriptsFolder() / kDocsFolder
                         : rex::string::to_path(path);
        const size_t written = LuaDocs::Build().Write(out);
        REXBD_INFO("lua docs wrote {} files to {}", written,
                   rex::string::PathToUTF8(out));
      },
      StepPhase::After);
}

std::vector<LuaModStatus> LuaMods::Status() const {
  std::scoped_lock lock(mutex_);
  return status_;
}

} // namespace bd::engine
