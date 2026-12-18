/**
 * @file    ui/dev_panel/skill_editor.h
 * @brief   The editor of the skill tab: loads the selected row or file into
 *          the form, has the engine thread check the Lua text, and saves,
 *          applies, deletes or gives the technique.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/engine.h"
#include "ui/dev_panel/effects_section.h"
#include "ui/dev_panel/presentation_section.h"
#include "ui/dev_panel/skill_form.h"

namespace bd::ui {

class SkillEditor {
public:
  static constexpr std::string_view kTab = "skill";

  explicit SkillEditor(std::function<std::set<u32>()> usedIds);

  void Reset();
  void Forget();
  void Select(u32 row, u32 fileId, const engine::PanelSnapshot &panel);
  void Draw(const engine::PanelSnapshot &panel, float height);

private:
  enum class Purpose : u8 { kSelect, kDuplicate };

  void Ask(const engine::PanelSnapshot &panel, const std::string &key);
  void AskLists(const engine::PanelSnapshot &panel);
  const engine::PanelFile *FileOf(const engine::PanelSnapshot &panel,
                                  u32 id) const;
  i64 RowNow(const engine::PanelSnapshot &panel) const;
  u32 FreeFileNumber() const;
  void StartNew();
  void StartDuplicate(const engine::PanelSnapshot &panel);
  void Receive(const engine::PanelCopy &copy);
  void Poll(const engine::PanelSnapshot &panel);
  bool Dirty() const;
  void Sync(const engine::PanelSnapshot &panel);
  bool Running(const engine::PanelSnapshot &panel) const;
  bool CanWrite(const engine::PanelSnapshot &panel) const;
  void Send(const engine::PanelSnapshot &panel, engine::PanelSave save,
            bool apply);
  std::string StatusLine(const engine::PanelSnapshot &panel) const;
  void DrawToolbar(const engine::PanelSnapshot &panel);
  void DrawFields(const engine::PanelSnapshot &panel);
  void DrawGive(const engine::PanelSnapshot &panel);

  std::function<std::set<u32>()> usedIds_;

  SkillForm cur_;
  SkillForm base_;
  SkillForm fileForm_;
  Given kept_;
  u32 fileNumber_ = 0;
  bool active_ = false;
  bool loading_ = false;
  bool unreadable_ = false;
  bool isNew_ = false;
  bool update_ = false;
  bool onDisk_ = false;
  bool locked_ = false;
  bool hasFile_ = false;
  bool justLoaded_ = false;
  bool confirmDelete_ = false;
  Purpose purpose_ = Purpose::kSelect;
  std::string fileText_;
  std::vector<engine::PanelIssue> fileIssues_; // what reading the file found
  std::vector<std::string> notes_;

  std::string loadedText_;
  std::string text_;
  Given given_;
  std::vector<engine::PanelIssue> issues_;
  bool checked_ = false;
  bool noChange_ = false;

  u64 serial_ = 0;
  u64 copySerial_ = 0;
  u64 checkSerial_ = 0;
  std::string checkedText_;
  bool checkSent_ = false;
  u64 job_ = 0;
  std::string jobText_;
  u64 giveJob_ = 0;
  int giveMember_ = 0;
  bool deleting_ = false;
  std::map<std::string, int> askedAt_;
  bool askedEffects_ = false;
  EffectsSection effects_;
  PresentationSection presentation_;
};

} // namespace bd::ui
