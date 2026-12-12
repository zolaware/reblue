/**
 * @file    ui/dev_panel/skill_editor.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/dev_panel/skill_editor.h"

#include <algorithm>
#include <format>
#include <utility>

#include <imgui.h>

#include "ui/dev_panel/widgets.h"

namespace bd::ui {

namespace {

using engine::LuaMods;
using engine::PanelIssue;
using engine::PanelOutcome;
using engine::PanelSnapshot;
using engine::SkillCapture;

constexpr u32 kFirstFileNumber = 1;
constexpr u32 kLuaLines = 8;

// The issue, naming the panel's own mod when it reports that another mod
// added the id.
PanelIssue Named(PanelIssue issue) {
  if (issue.field == "id" &&
      issue.message.find("already added by the mod") != std::string::npos)
    issue.message +=
        std::format(" (this panel's mod is {})", LuaMods::kPanelFolder);
  return issue;
}

std::string IssueLine(const PanelIssue &issue) {
  return issue.field.empty()
             ? issue.message
             : std::format("{}: {}", issue.field, issue.message);
}

} // namespace

SkillEditor::SkillEditor(std::function<std::set<u32>()> usedIds)
    : usedIds_(std::move(usedIds)) {}

void SkillEditor::Reset() {
  active_ = loading_ = unreadable_ = isNew_ = update_ = onDisk_ = locked_ =
      false;
  hasFile_ = justLoaded_ = confirmDelete_ = deleting_ = false;
  cur_ = base_ = fileForm_ = SkillForm();
  fileNumber_ = 0;
  kept_.clear();
  notes_.clear();
  fileIssues_.clear();
  issues_.clear();
  text_.clear();
  loadedText_.clear();
  checkedText_.clear();
  checkSent_ = checked_ = noChange_ = false;
  job_ = giveJob_ = 0;
}

void SkillEditor::Forget() {
  askedAt_.clear();
  askedEffects_ = false;
}

void SkillEditor::Ask(const PanelSnapshot &panel, const std::string &key) {
  const bool have = key == "cues"
                        ? panel.choices && !panel.choices->cues.empty()
                        : Numbers(panel, key) != nullptr;
  if (have)
    return;
  const int frame = ImGui::GetFrameCount();
  const auto [at, fresh] = askedAt_.try_emplace(key, frame);
  if (!fresh && frame - at->second < 120)
    return;
  at->second = frame;
  LuaMods::Get().RequestPanelChoices(key);
}

void SkillEditor::AskLists(const PanelSnapshot &panel) {
  for (const char *key : {"cues", "sub:a"})
    Ask(panel, key);
  if (askedEffects_)
    return;
  askedEffects_ = true;
  LuaMods::Get().RequestBrowse(kEffectTab);
}

const engine::PanelFile *SkillEditor::FileOf(const PanelSnapshot &panel,
                                             u32 id) const {
  for (const engine::PanelFile &file : panel.files)
    if (file.id == id)
      return &file;
  return nullptr;
}

i64 SkillEditor::RowNow(const PanelSnapshot &panel) const {
  if (update_)
    return cur_.id;
  if (const engine::PanelFile *file = FileOf(panel, fileNumber_))
    return file->row;
  return isNew_ ? 0 : cur_.id;
}

void SkillEditor::Select(u32 row, u32 fileId, const PanelSnapshot &panel) {
  Reset();
  active_ = true;
  loading_ = true;
  purpose_ = Purpose::kSelect;
  fileNumber_ = fileId ? fileId : row;
  cur_.id = base_.id = row;
  if (const engine::PanelFile *file =
          fileId ? FileOf(panel, fileId) : nullptr) {
    hasFile_ = true;
    fileText_ = file->text;
    const SkillCapture *capture = file->capture.get();
    if (capture)
      for (const PanelIssue &issue : capture->issues)
        fileIssues_.push_back(Named(issue));
    if (capture && capture->definition) {
      fileForm_ = SkillForm::FromCapture(*capture);
      kept_ = fileForm_.given;
    } else {
      locked_ = true;
    }
  }
  copySerial_ = ++serial_;
  if (row != 0)
    LuaMods::Get().RequestPanelCopy(copySerial_, row);
  else
    Receive(engine::PanelCopy{});
}

u32 SkillEditor::FreeFileNumber() const {
  const std::set<u32> used = usedIds_ ? usedIds_() : std::set<u32>();
  u32 number = kFirstFileNumber;
  while (used.contains(number))
    ++number;
  return number;
}

void SkillEditor::StartNew() {
  const u32 number = FreeFileNumber();
  Reset();
  active_ = true;
  isNew_ = true;
  cur_ = base_ = SkillForm::Default();
  fileNumber_ = number;
  justLoaded_ = true;
}

void SkillEditor::StartDuplicate(const PanelSnapshot &panel) {
  if (!active_ || unreadable_ || locked_)
    return;
  const SkillForm from = cur_;
  const bool fromNew = isNew_;
  const u32 sourceRow = static_cast<u32>(RowNow(panel));
  if (!fromNew && sourceRow == 0)
    return;
  const u32 number = FreeFileNumber();
  if (fromNew) {
    Reset();
    active_ = true;
    isNew_ = true;
    cur_ = base_ = from;
    cur_.id = base_.id = 0;
    fileNumber_ = number;
    cur_.given.clear();
    justLoaded_ = true;
    return;
  }
  Reset();
  active_ = true;
  loading_ = true;
  purpose_ = Purpose::kDuplicate;
  fileNumber_ = number;
  copySerial_ = ++serial_;
  LuaMods::Get().RequestPanelCopy(copySerial_, sourceRow);
}

void SkillEditor::Receive(const engine::PanelCopy &copy) {
  loading_ = false;
  if (purpose_ == Purpose::kDuplicate) {
    const u32 id = static_cast<u32>(cur_.id);
    if (!copy.copy) {
      notes_.push_back("the row could not be read, so nothing was copied "
                       "and the presentation is blank");
      cur_ = base_ = SkillForm::Default();
      cur_.id = base_.id = id;
      isNew_ = true;
      justLoaded_ = true;
      return;
    }
    cur_ = SkillForm::FromDefinition(copy.copy->definition);
    cur_.id = id;
    base_ = cur_;
    isNew_ = true;
    update_ = false;
    notes_ = copy.copy->notes;
    notes_.push_back(copy.copy->stock
                         ? "copied from a stock row, with its presentation "
                           "rows as written there"
                         : "copied from a row a mod defined");
    justLoaded_ = true;
    return;
  }

  if (!copy.copy) {
    if (hasFile_ && !locked_) {
      const i64 row = cur_.id;
      cur_ = base_ = fileForm_;
      cur_.id = base_.id = row;
      update_ = false;
      justLoaded_ = true;
      return;
    }
    if (locked_)
      return;
    unreadable_ = true;
    return;
  }
  base_ = SkillForm::FromDefinition(copy.copy->definition);
  update_ = copy.copy->stock;
  notes_ = copy.copy->notes;
  cur_ = base_;
  if (hasFile_ && !locked_) {
    if (update_)
      cur_.Overlay(fileForm_);
    else
      cur_ = fileForm_;
    cur_.id = base_.id;
  }
  justLoaded_ = true;
}

void SkillEditor::Poll(const PanelSnapshot &panel) {
  AskLists(panel);
  if (loading_ && panel.copy.serial == copySerial_)
    Receive(panel.copy);
  if (!active_)
    return;
  onDisk_ = FileOf(panel, fileNumber_) != nullptr;
  if (job_ != 0 && panel.result.job == job_ &&
      panel.result.outcome != PanelOutcome::kRunning &&
      panel.result.outcome != PanelOutcome::kNone) {
    if (deleting_) {
      Reset();
      return;
    }
    if (panel.result.outcome != PanelOutcome::kFailed)
      loadedText_ = jobText_;
  }
}

bool SkillEditor::Dirty() const {
  return (isNew_ && !onDisk_) || text_ != loadedText_;
}

void SkillEditor::Sync(const PanelSnapshot &panel) {
  if (!active_ || loading_ || unreadable_ || locked_)
    return;
  given_ = update_ ? cur_.UpdateFields(base_, kept_) : Given();
  text_ = cur_.Text(given_, update_, fileNumber_);
  if (justLoaded_) {
    justLoaded_ = false;
    if (!isNew_ || onDisk_ || hasFile_)
      loadedText_ = text_;
    else
      loadedText_.clear();
  }
  noChange_ = update_ && given_.empty();
  if (!checkSent_ || text_ != checkedText_) {
    checkSent_ = true;
    checkedText_ = text_;
    checkSerial_ = 0;
    if (!noChange_) {
      checkSerial_ = ++serial_;
      LuaMods::Get().RequestPanelCheck(checkSerial_, fileNumber_, text_);
    }
  }
  checked_ = checkSerial_ != 0 && panel.check.serial == checkSerial_;
  // What the file held that the form leaves out stays listed until the form
  // is changed.
  if (text_ != loadedText_)
    fileIssues_.clear();
  issues_ = fileIssues_;
  if (checked_)
    for (PanelIssue issue : panel.check.issues) {
      issue = Named(std::move(issue));
      const bool listed =
          std::any_of(issues_.begin(), issues_.end(), [&](const PanelIssue &i) {
            return i.field == issue.field && i.message == issue.message;
          });
      if (!listed)
        issues_.push_back(std::move(issue));
    }
  if (!cur_.chargeSub.empty())
    Ask(panel, "sub:" + cur_.chargeSub);
  if (!cur_.reflectSub.empty())
    Ask(panel, "sub:" + cur_.reflectSub);
  if (const std::string key = cur_.EffectListKey(); !key.empty())
    Ask(panel, key);
}

bool SkillEditor::Running(const PanelSnapshot &panel) const {
  return job_ != 0 && panel.result.job == job_ &&
         panel.result.outcome == PanelOutcome::kRunning;
}

bool SkillEditor::CanWrite(const PanelSnapshot &panel) const {
  return active_ && !loading_ && !unreadable_ && !locked_ && checked_ &&
         issues_.empty() && !noChange_ && !Running(panel);
}

void SkillEditor::Send(const PanelSnapshot &, engine::PanelSave save,
                       bool apply) {
  jobText_ = text_;
  job_ = LuaMods::Get().RequestPanelSave(std::move(save), apply);
  confirmDelete_ = false;
}

std::string SkillEditor::StatusLine(const PanelSnapshot &panel) const {
  if (job_ == 0 || panel.result.job != job_)
    return {};
  switch (panel.result.outcome) {
  case PanelOutcome::kRunning:
    return "working";
  case PanelOutcome::kDone:
    return panel.result.text;
  case PanelOutcome::kRefused:
    return "refused: " + panel.result.text;
  case PanelOutcome::kFailed:
    return "failed: " + panel.result.text;
  case PanelOutcome::kNone:
    break;
  }
  return {};
}

void SkillEditor::DrawToolbar(const PanelSnapshot &panel) {
  if (ImGui::Button("New"))
    StartNew();
  ImGui::SameLine();
  ImGui::BeginDisabled(!active_ || loading_ || unreadable_ || locked_);
  if (ImGui::Button("Duplicate"))
    StartDuplicate(panel);
  ImGui::EndDisabled();
  ImGui::SameLine();

  const bool writable = CanWrite(panel);
  const bool appliable = locked_ ? active_ && !Running(panel) : writable;
  ImGui::BeginDisabled(!appliable || !panel.blocker.empty());
  if (ImGui::Button("Apply"))
    Send(panel, {fileNumber_, locked_ ? fileText_ : text_, false}, true);
  ImGui::EndDisabled();
  ImGui::SameLine();

  ImGui::BeginDisabled(!active_ || loading_ || !Dirty());
  if (ImGui::Button("Revert")) {
    if (isNew_ && !onDisk_)
      Reset();
    else
      Select(static_cast<u32>(RowNow(panel)), fileNumber_, panel);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();

  ImGui::BeginDisabled(!active_ || loading_ || unreadable_ || locked_);
  if (ImGui::Button("Copy"))
    ImGui::SetClipboardText(text_.c_str());
  ImGui::EndDisabled();
  ImGui::SameLine();

  ImGui::BeginDisabled(!writable);
  if (ImGui::Button("Save"))
    Send(panel, {fileNumber_, text_, false}, false);
  ImGui::EndDisabled();
  ImGui::SameLine();

  ImGui::BeginDisabled(!active_ || !onDisk_ || Running(panel));
  if (ImGui::Button("Delete")) {
    if (confirmDelete_) {
      Send(panel, {fileNumber_, {}, true}, true);
      deleting_ = true;
    } else {
      confirmDelete_ = true;
    }
  }
  ImGui::EndDisabled();
  if (confirmDelete_) {
    ImGui::SameLine();
    ImGui::TextDisabled("press Delete again to remove %lld.lua and apply",
                        static_cast<long long>(fileNumber_));
  }
  if (!panel.blocker.empty()) {
    ImGui::TextColored(kIssueColor, "Apply is off: %s", panel.blocker.c_str());
  }
}

void SkillEditor::DrawFields(const PanelSnapshot &panel) {
  if (update_) {
    Label("id");
    WholeInput("##id", cur_.id);
    Hint(RangeHint(SkillForm::Field("id")));
    ShowIssues(issues_, "id");
  } else {
    Label("key");
    ImGui::TextUnformatted(SkillForm::RowKey(fileNumber_).c_str());
    const i64 row = RowNow(panel);
    Hint(row ? std::format("number {} in this run", row)
             : std::string("a number is given when applied"));
    ShowIssues(issues_, "key");
    ShowIssues(issues_, "id");
  }

  Label("name");
  TextInput("##name", cur_.name, kControlWidth);
  ShowIssues(issues_, "name");
  Label("description");
  TextInput("##description", cur_.desc, kControlWidth);
  ShowIssues(issues_, "description");

  Label("command");
  MemberCombo("##command", cur_.command, SkillForm::Field("command"));
  ShowIssues(issues_, "command");
  Label("usable");
  MaskChecks(cur_.usable, SkillForm::Field("usable"));
  ShowIssues(issues_, "usable");
  Label("target_side");
  MemberCombo("##target_side", cur_.targetSide,
              SkillForm::Field("target_side"));
  ShowIssues(issues_, "target_side");
  Label("target_shape");
  MemberCombo("##target_shape", cur_.targetShape,
              SkillForm::Field("target_shape"));
  ShowIssues(issues_, "target_shape");
  Label("reach");
  MemberCombo("##reach", cur_.reach, SkillForm::Field("reach"));
  ShowIssues(issues_, "reach");

  Label("mp");
  WholeInput("##mp", cur_.mp);
  Hint(RangeHint(SkillForm::Field("mp")));
  ShowIssues(issues_, "mp");
  Label("charge_time");
  WholeInput("##charge_time", cur_.chargeTime);
  Hint(RangeHint(SkillForm::Field("charge_time")));
  ShowIssues(issues_, "charge_time");

  Label("area_mode");
  MemberCombo("##area_mode", cur_.areaMode, SkillForm::Field("area_mode"));
  ImGui::SameLine();
  WholeInput("##area_mode_number", cur_.areaMode, kLetterWidth + 30.0f);
  ShowIssues(issues_, "area_mode");
  const bool noCharge = MemberName(engine::kAreaModeSet, cur_.areaMode) ==
                        SkillForm::Field("area_mode").fallback;
  ImGui::BeginDisabled(noCharge);
  Label("charge");
  WholeInput("##charge", cur_.charge);
  Hint(RangeHint(SkillForm::Field("charge")));
  ShowIssues(issues_, "charge");
  ImGui::EndDisabled();
  Label("charge_area");
  WholeInput("##charge_area", cur_.chargeArea);
  Hint(MemberName(engine::kAreaModeSet, cur_.areaMode) == "hits_grow"
           ? std::string("0 to 99 with hits_grow")
           : RangeHint(SkillForm::Field("charge_area")));
  ShowIssues(issues_, "charge_area");

  Label("flags");
  MaskChecks(cur_.flags, SkillForm::Field("flags"));
  ShowIssues(issues_, "flags");
  ImGui::SetCursorPosX(kLabelWidth);
  WholeInput("##flags", cur_.flags);
  Hint(RangeHint(SkillForm::Field("flags")));

  effects_.Draw(cur_.effects, issues_);
  presentation_.Draw(cur_, panel, issues_);
}

void SkillEditor::DrawGive(const PanelSnapshot &panel) {
  const bool any = !panel.members.empty();
  giveMember_ = std::clamp(
      giveMember_, 0, any ? static_cast<int>(panel.members.size()) - 1 : 0);
  ImGui::SetNextItemWidth(kControlWidth);
  const std::string preview =
      any ? panel.members[static_cast<size_t>(giveMember_)].name : "-";
  if (ImGui::BeginCombo("##member", preview.c_str())) {
    for (size_t i = 0; i < panel.members.size(); ++i)
      if (ImGui::Selectable(panel.members[i].name.c_str(),
                            static_cast<int>(i) == giveMember_))
        giveMember_ = static_cast<int>(i);
    ImGui::EndCombo();
  }
  ImGui::SameLine();
  const u32 row = static_cast<u32>(RowNow(panel));
  ImGui::BeginDisabled(!any || !active_ || loading_ || unreadable_ || row == 0);
  if (ImGui::Button("Give"))
    giveJob_ = LuaMods::Get().RequestPanelGive(
        panel.members[static_cast<size_t>(giveMember_)].slot, row);
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::TextDisabled("the game does not save granted techniques");
  if (giveJob_ != 0 && panel.give.job == giveJob_) {
    const char *kind = panel.give.outcome == PanelOutcome::kDone ? "give"
                       : panel.give.outcome == PanelOutcome::kRefused
                           ? "give refused"
                           : "give failed";
    ImGui::TextUnformatted(
        std::format("{}: {}", kind, panel.give.text).c_str());
  }
}

void SkillEditor::Draw(const PanelSnapshot &panel, float height) {
  Poll(panel);
  Sync(panel);

  if (!active_) {
    DrawToolbar(panel);
    ImGui::TextDisabled("select a row, or New");
    return;
  }

  std::string title = std::format("{}  {}", fileNumber_, cur_.name);
  if (update_)
    title += "  update of a stock row";
  else if (isNew_ && !onDisk_)
    title += "  new row";
  if (Dirty() && !loading_)
    title += "  unsaved";
  if (locked_)
    title += "  locked";
  ImGui::TextUnformatted(title.c_str());
  DrawToolbar(panel);

  const std::string status = StatusLine(panel);
  if (!status.empty())
    ImGui::TextUnformatted(status.c_str());
  else if (loading_)
    ImGui::TextDisabled("reading the row");
  else if (noChange_)
    ImGui::TextDisabled("a stock row: change a field to make an update");
  else if (!checked_ && !locked_ && !unreadable_)
    ImGui::TextDisabled("checking");
  for (const std::string &note : notes_)
    ImGui::TextDisabled("%s", note.c_str());
  const std::vector<PanelIssue> &listed = locked_ ? fileIssues_ : issues_;
  if (!listed.empty() && !loading_) {
    if (locked_)
      ImGui::TextColored(kIssueColor, "%zu problem(s) reading the file",
                         listed.size());
    else
      ImGui::TextColored(kIssueColor, "%zu problem(s), Apply and Save are off",
                         listed.size());
    for (const PanelIssue &issue : listed)
      ImGui::TextColored(kIssueColor, "  %s", IssueLine(issue).c_str());
  }

  const float bottom =
      ImGui::GetTextLineHeightWithSpacing() * static_cast<float>(kLuaLines) +
      ImGui::GetFrameHeightWithSpacing() * 3.0f;
  const float room = std::max(ImGui::GetContentRegionAvail().y - bottom, 80.0f);
  (void)height;
  if (ImGui::BeginChild("##fields", ImVec2(0.0f, room),
                        ImGuiChildFlags_Borders)) {
    if (loading_) {
      ImGui::TextDisabled("reading the row");
    } else if (unreadable_) {
      ImGui::TextWrapped("this row cannot be read, so it cannot be edited: "
                         "it is a built-in row or an enemy script row");
    } else if (locked_) {
      ImGui::TextWrapped("%s.lua defines no technique the form can show, "
                         "for the problems listed above. It is shown as it "
                         "is and is never rewritten.",
                         std::to_string(fileNumber_).c_str());
      ImGui::TextUnformatted(fileText_.c_str());
    } else {
      DrawFields(panel);
    }
  }
  ImGui::EndChild();

  const std::string &shown = locked_ ? fileText_ : text_;
  std::string copyText = shown;
  ImGui::InputTextMultiline(
      "##lua", copyText.data(), copyText.size() + 1,
      ImVec2(-1.0f, ImGui::GetTextLineHeightWithSpacing() *
                        static_cast<float>(kLuaLines)),
      ImGuiInputTextFlags_ReadOnly);
  DrawGive(panel);
}

} // namespace bd::ui
