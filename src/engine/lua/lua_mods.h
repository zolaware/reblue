/**
 * @file    engine/lua/lua_mods.h
 * @brief   The Lua scripts of every enabled mod, and the engine events
 *          delivered to them.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/types.h>

#include "engine/events.h"
#include "engine/db/game_tables.h"
#include "engine/mirror.h"
#include "engine/save/save_manager.h"
#include "engine/script/script.h"

struct lua_State;

namespace bd::engine {

class LuaMod;
struct LuaModInfo;

// Every row of one db collection as plain text, taken on the engine
// thread, with the map that was loaded at the time.
struct BrowseSnapshot {
  std::string collection;
  std::string map;
  std::string nameField;
  bool textKeyed = false;
  bool knowsAdded = false;
  size_t tableSize = 0;
  u64 serial = 0;
  std::vector<MirrorRow> rows;
};

struct LoadedMap {
  u32 script = 0;
  Script task;
  std::string name;
  u32 category = 0;
  u32 area = 0;
  u32 sub = 0;
  std::string displayName;
};

// The one outcome the dev panel shows for a save, an apply or a give.
enum class SavePhase : u8 { kNone, kRestoring, kInPlay };

enum class PanelOutcome : u8 { kNone, kRunning, kDone, kRefused, kFailed };

struct PanelResult {
  u64 job = 0;
  PanelOutcome outcome = PanelOutcome::kNone;
  std::string text;
};

struct PanelIssue {
  std::string field;
  std::string message;
};

struct PanelCheck {
  u64 serial = 0;
  std::vector<PanelIssue> issues;
};

struct PanelCopy {
  u64 serial = 0;
  u32 id = 0;
  std::optional<SkillCopy> copy;
};

// A skill file as db.skill:Add reads it in a state that adds nothing,
// followed by the checks the add runs. definition is empty unless the file
// made exactly one db.skill:Add call. Entries of definition->effects
// at the positions of inlineEffects stand for the effects defined there. With
// any issue the definition holds only what could be read.
struct SkillCapture {
  std::optional<SkillDefinition> definition;
  std::vector<std::pair<size_t, EffectDefinition>> inlineEffects;
  std::vector<PanelIssue> issues;
};

// A skill file of the dev panel's mod folder, as it is on disk, and what it
// defines.
struct PanelFile {
  u32 id = 0;
  u32 row = 0;
  std::string text;
  std::shared_ptr<const SkillCapture> capture;
};

struct PanelMember {
  u32 slot = 0;
  std::string name;

  bool operator==(const PanelMember &) const = default;
};

// Lists the dev panel asks for once, kept until the mods load again.
struct PanelChoices {
  std::map<std::string, std::vector<u32>, std::less<>> numbers;
  std::vector<std::string> cues;
};

// Everything the engine thread publishes for the dev panel besides the rows.
struct PanelSnapshot {
  u64 serial = 0;
  std::string blocker;
  bool filesRead = false;
  std::vector<PanelFile> files;
  std::vector<PanelMember> members;
  PanelResult result;
  PanelResult give;
  PanelCheck check;
  PanelCopy copy;
  std::shared_ptr<const PanelChoices> choices;
};

struct PanelSave {
  u32 id = 0;
  std::string text;
  bool remove = false;
};

struct LuaModStatus {
  std::string folder;
  bool failed = false;
  size_t memoryBytes = 0;
  std::vector<std::pair<std::string, size_t>> handlers; // event, count
};

class LuaMods {
public:
  static LuaMods &Get();

  // Subscribes to every bus event, once.
  void Init();

  // After the title unloaded. Closes every mod state and the scratch state
  // without publishing PreModUnloaded, and clears what the mods left behind,
  // so the next Step loads the mods as at startup.
  void Reset();

  // Engine thread, once per game step. Loads the scripts again when the mod
  // loadout changed or a reload was asked for, then publishes OnTick when a
  // logic tick is due.
  void Step();

  // Any thread. Posts the reload to the engine thread. An empty folder means
  // every mod, and clears the scratch state too.
  void RequestReload(std::string_view folder = {});

  // Any thread. Posts them to the engine thread to run in the scratch
  // state, one long-lived state with no mod folder. A relative path is taken
  // from the scripts folder beside the mods folder. Everything a run creates
  // belongs to its file, so running a file again first removes what its last
  // run created, and lua_exec chunks belong to one shared owner that a reset
  // clears with the state.
  void RequestScratchRun(std::string_view path);
  void RequestScratchExec(std::string_view code);
  void RequestScratchReset();

  // Removes the handlers and models a file's runs created, without running it.
  void RequestScratchStop(std::string_view path);

  // Any thread. Posts writing the Lua API reference to the engine thread. An
  // empty folder means docs in the scripts folder.
  void RequestDocs(std::string_view folder);

  // Any thread. The state as of the last Step.
  std::vector<LuaModStatus> Status() const;

  // The db collections the dev panel lists, in tab order.
  static const std::vector<std::string_view> &BrowseNames();

  // Any thread. Copies the rows of the collection into a snapshot on the
  // engine thread.
  void RequestBrowse(std::string_view collection);

  // Any thread. The last snapshot Step took of the collection, null before the
  // first. The snapshot is never changed after it is published.
  std::shared_ptr<const BrowseSnapshot>
  Browse(std::string_view collection) const;

  // Any thread. While on, Step takes the snapshots it already holds again when
  // the loaded map or a collection's row count changes.
  void SetBrowsing(bool on);

  // The mod folder under the mods folder that holds the dev panel's skills.
  static constexpr std::string_view kPanelFolder = "dev_panel";

  // The call name of the skill definition, the text its messages name it by.
  static std::string_view SkillCall();

  static std::optional<size_t> ListPosition(std::string_view folder);

  static const LuaField *EffectParamField(u32 type);

  // Every enum set, in the order the table lists them.
  static std::span<const EnumSet *const> EnumSets();

  // Every collection the dev panel can browse, in the order it lists them.
  static std::span<const MirrorCollection *const> Collections();

  // Any thread. Each is posted to the engine thread, and the result shows in
  // Panel. Nothing is carried out while the dev panel is closed.
  // RequestPanelSave writes the skill file of the dev panel's mod, or deletes
  // it, and with apply loads the mod's definitions again and rebuilds the
  // tables. It returns the job number the result carries. RequestPanelFiles
  // reads the files and captures each whose text changed since its last
  // capture. RequestPanelCheck captures the text as the skill file id.
  u64 RequestPanelSave(PanelSave edit, bool apply);
  void RequestPanelFiles();
  void RequestPanelCheck(u64 serial, u32 id, std::string text);
  void RequestPanelCopy(u64 serial, u32 id);
  void RequestPanelChoices(std::string_view key);
  u64 RequestPanelGive(u32 slot, u32 skill);

  // Any thread. The last state Step published, null while the dev panel is
  // closed. A snapshot is never changed after it is published.
  std::shared_ptr<const PanelSnapshot> Panel() const;

  // Engine thread. Runs every handler of event in every mod, lowest mod in
  // the load order first and the highest last. after is as for
  // LuaMod::Dispatch.
  void Forward(
      std::string_view event, const std::function<i32(lua_State *)> &fill,
      const std::function<void(lua_State *)> &after = {},
      const std::function<std::optional<std::string>(lua_State *)> &result =
          {});

  // Whether any mod has a live handler for event.
  bool HasHandlers(std::string_view event) const;

  // Engine thread. Runs the OnPreMapLoaded hooks of every mod and then its
  // script file for the scene, lowest mod in the load order first.
  void RunMapInit(const Script &script, bool rebind);

  Script MapScript() const;

  bool HasMapInit() const;

  // Whether an enabled mod ships a script file for the scene this script task
  // loaded.
  bool HasSceneScript(const Script &script) const;

  // Engine thread. Drops the entry functions bound to one script task and
  // the entries defined for it, and ends a dialog running on it.
  void DropMap(const Script &script);

  // Engine thread. Forgets the function any mod bound to one entry.
  void DropEntry(const Script &script, u32 entryId);

  // Engine thread. The mod whose function is bound to the entry, null when
  // none is.
  LuaMod *EntryOwner(const Script &script, u32 entryId) const;

  void CaptureSaveData();
  const SaveSession *Session() const;
  void OpenSaveSession();
  void BeginSaveSession(u32 task);
  SaveLoaded EndSaveSession();
  void CloseSaveSession(u32 task);

  const LuaModInfo *InfoById(std::string_view id) const;
  const LuaModInfo *InfoByFolder(std::string_view folder) const;
  std::vector<const LuaModInfo *> LoadedInfos() const;

private:
  LuaMods();
  ~LuaMods();

  template <class... E> void SubscribeAll(EventList<E...>);

  void DeliverLoaded(const Script &script);
  void DeliverUnloaded(const Script &script);
  void ReleaseLoaded(const Script &script);
  void StepHeldMap();
  void UnloadAllMaps();
  void ForwardMap(std::string_view event, u32 script,
                  const std::function<i32(lua_State *)> &fill);

  struct ScratchJob {
    enum class Kind { Run, Exec, Reset, Stop };
    Kind kind = Kind::Exec;
    std::string text;
  };

  void QueueScratch(ScratchJob::Kind kind, std::string_view text);
  void RunScratch(const ScratchJob &job);
  // The folder the scratch state runs its files from, beside the mods folder.
  static std::filesystem::path ScriptsFolder();
  std::filesystem::path ScratchPath(const std::string &text) const;
  LuaMod *Scratch();
  void LoadAll();
  void ReloadOne(const std::string &folder);
  toml::table CarriedSaveData(const LuaMod &mod) const;
  const toml::table &SessionSaveData(std::string_view id) const;
  void ReloadNow(const std::string &folder);
  void AfterLoad();
  void PublishStatus();
  void RebindLoadedMap();
  void ServeBrowse();
  void TakeBrowse(std::string_view collection, const std::string &map);

  struct PanelJob {
    u64 id = 0;
    PanelSave edit;
    bool apply = false;
  };
  struct PanelGive {
    u64 id = 0;
    u32 slot = 0;
    u32 skill = 0;
  };
  enum class ApplyPhase : u8 { kIdle, kReloading, kRebuilding };
  struct ApplyState {
    ApplyPhase phase = ApplyPhase::kIdle;
    u64 job = 0;
    u64 reload = 0;
    u64 steps = 0;
  };

  std::string CurrentMap() const;
  bool PanelOpen() const;
  u64 NextPanelJob();
  void RunPanelJob(PanelJob job);
  void StepPanel();
  void BeginPanelJob(const PanelJob &job);
  void StepApply();
  void FinishPanelJob(PanelOutcome outcome, std::string text);
  bool WritePanelFile(const PanelSave &edit, std::string &error);
  std::vector<PanelFile> ReadPanelFiles();
  void GivePanel(const PanelGive &give);

  // Runs the text of the dev panel's skill file id in a capture state of its
  // own, which is never in mods_, and checks the one definition it made. No
  // row is added and no event is published.
  SkillCapture CaptureSkill(u32 id, const std::string &text) const;

  // Appends the refusals the checks of AddSkill and AddEffect give the
  // definition, as the issues of the fields they are about.
  static void CheckCaptured(SkillCapture &capture);
  void ChoosePanel(const std::string &key);
  void PublishPanel(const std::function<void(PanelSnapshot &)> &change);

  std::vector<std::unique_ptr<LuaMod>> mods_; // mod load order
  std::unique_ptr<LuaMod> scratch_;           // after every mod in dispatch
  u64 loaded_revision_ = 0;

  std::vector<LoadedMap> loaded_;
  std::optional<u32> heldLoaded_;
  Script heldScript_;
  u32 heldTicks_ = 0;
  std::optional<u32> hookMap_;

  SaveSession save_session_;
  SavePhase save_phase_ = SavePhase::kNone;
  u32 save_task_ = 0;

  mutable std::mutex mutex_; // status_, the browse state and the panel state
  std::vector<LuaModStatus> status_;
  std::map<std::string, std::shared_ptr<const BrowseSnapshot>, std::less<>>
      browse_;
  std::atomic<bool> browsing_ = false;
  u64 browse_serial_ = 0;

  u64 panel_job_ = 0;
  std::shared_ptr<const PanelSnapshot> panel_;
  ApplyState apply_; // engine thread only
  u64 panel_revision_ = 0;
  bool panel_stale_ = false;

  struct PanelCapture {
    size_t textHash = 0;
    std::shared_ptr<const SkillCapture> capture;
  };
  std::map<u32, PanelCapture> panel_captures_; // engine thread only
};

} // namespace bd::engine
