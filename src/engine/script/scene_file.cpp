/**
 * @file    engine/script/scene_file.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/script/scene_file.h"

#include <rex/string/text.h>

#include "core/mem.h"

namespace bd::engine {

namespace {

constexpr u32 kSpawnModeAreaShift = 16;
constexpr u32 kSpawnModeModeMask = 0xFFFF;
constexpr u32 kRenderFlagsMovementMask = 0xFF;
constexpr u32 kRenderFlagsPauseShift = 4;

} // namespace

i32 SceneBlock::ChapterMin() const {
  const auto *self = Self<SceneBlock_t>();
  return self ? static_cast<i32>(self->chapterMin) : 0;
}

i32 SceneBlock::ChapterMax() const {
  const auto *self = Self<SceneBlock_t>();
  return self ? static_cast<i32>(self->chapterMax) : 0;
}

SceneCondition SceneBlock::Condition(u32 index) const {
  const auto *self = Self<SceneBlock_t>();
  if (!self || index >= kSceneConditionCount)
    return {};
  const SceneCondition_t &c = self->conditions[index];
  return SceneCondition{static_cast<u32>(c.type), static_cast<u32>(c.operand),
                        static_cast<u32>(c.op), static_cast<u32>(c.value)};
}

SceneBlockType SceneBlock::Type() const {
  const auto *self = Self<SceneBlock_t>();
  return static_cast<SceneBlockType>(self ? static_cast<u32>(self->blockType)
                                          : 0);
}

u32 SceneBlock::TypeData() const {
  const auto *self = Self<SceneBlock_t>();
  return self ? static_cast<u32>(self->typeData) : 0;
}

SceneBlock SceneBlock::Next() const {
  const auto *self = Self<SceneBlock_t>();
  return SceneBlock(self ? static_cast<u32>(self->next) : 0);
}

u32 SceneMovement::SpawnMode() const {
  return (static_cast<u32>(area) << kSpawnModeAreaShift) |
         static_cast<u32>(mode);
}

u32 SceneMovement::RenderFlags(u32 flags) const {
  return (flags & ~kRenderFlagsMovementMask) |
         (pauseLevel << kRenderFlagsPauseShift) | speedStep;
}

u32 SceneBlock::RenderFlags() const {
  const auto *self = Self<SceneBlock_t>();
  return self ? static_cast<u32>(self->renderFlags) : 0;
}

bool SceneBlock::SetRenderFlags(u32 flags) {
  auto *self = Self<SceneBlock_t>();
  if (!self)
    return false;
  self->renderFlags = flags;
  return true;
}

SceneMoveMode SceneBlock::MoveMode() const {
  const auto *self = Self<SceneBlock_t>();
  const u32 spawnMode = self ? static_cast<u32>(self->spawnMode) : 0;
  return static_cast<SceneMoveMode>(spawnMode & kSpawnModeModeMask);
}

bool SceneBlock::SetSpawnMode(u32 spawnMode) {
  auto *self = Self<SceneBlock_t>();
  if (!self)
    return false;
  self->spawnMode = spawnMode;
  return true;
}

bool SceneBlock::SetInteractionRadius(f32 radius) {
  auto *self = Self<SceneBlock_t>();
  if (!self)
    return false;
  self->interactionRadius = radius;
  return true;
}

void SceneBlock::ForEachInstruction(
    const std::function<void(const SceneInstruction &)> &fn) const {
  const auto *self = Self<SceneBlock_t>();
  if (!self)
    return;
  const u32 base = static_cast<u32>(self->bytecode);
  const u32 total = static_cast<u32>(self->bytecodeSize);
  if (!base || total < sizeof(ScriptOpRecord_t))
    return;

  for (u32 off = 0; total - off >= sizeof(ScriptOpRecord_t);) {
    const auto *head = mem::try_at<const ScriptOpRecord_t>(base + off);
    if (!head)
      return;
    const u32 size = static_cast<u32>(head->size);
    if (size < sizeof(ScriptOpRecord_t) || size > ScriptOpRecord_t::kMaxBytes ||
        size > total - off)
      return;

    const u32 words = ScriptOpRecord_t::ArgCount(size);
    const be_u32 *params = nullptr;
    if (words) {
      params = mem::try_at<const be_u32>(base + off +
                                         ScriptOpRecord_t::ArgOffset(0));
      if (!params)
        return;
    }
    fn(SceneInstruction{static_cast<u32>(head->opcode),
                        std::span<const be_u32>(params, words)});
    off += size;
  }
}

void SceneBlock::ForEachRecord(
    const std::function<void(u32 at, const SceneInstruction &)> &fn) const {
  u32 at = CodeStart();
  ForEachInstruction([&at, &fn](const SceneInstruction &ins) {
    const u32 here = at;
    at += ScriptOpRecord_t::Bytes(ins.params.size());
    fn(here, ins);
  });
}

u32 SceneEntry::Id() const {
  const auto *self = Self<SceneEntry_t>();
  return self ? static_cast<u32>(self->id) : 0;
}

SceneEntryType SceneEntry::Type() const {
  const auto *self = Self<SceneEntry_t>();
  return static_cast<SceneEntryType>(self ? static_cast<u32>(self->type) : 0);
}

Vec3 SceneEntry::Position() const {
  const auto *self = Self<SceneEntry_t>();
  if (!self)
    return {};
  return Vec3{static_cast<f32>(self->x), static_cast<f32>(self->y),
              static_cast<f32>(self->z)};
}

bool SceneEntry::SetPosition(const Vec3 &position) {
  auto *self = Self<SceneEntry_t>();
  if (!self)
    return false;
  self->x = position[0];
  self->y = position[1];
  self->z = position[2];
  return true;
}

f32 SceneEntry::Facing() const {
  const auto *self = Self<SceneEntry_t>();
  return self ? static_cast<f32>(self->facing) : 0.0f;
}

bool SceneEntry::SetFacing(f32 radians) {
  auto *self = Self<SceneEntry_t>();
  if (!self)
    return false;
  self->facing = radians;
  return true;
}

Vec3 SceneEntry::Extent() const {
  const auto *self = Self<SceneEntry_t>();
  if (!self)
    return {};
  return Vec3{static_cast<f32>(self->extent[0]),
              static_cast<f32>(self->extent[1]),
              static_cast<f32>(self->extent[2])};
}

f32 SceneEntry::Yaw() const {
  const auto *self = Self<SceneEntry_t>();
  return self ? static_cast<f32>(self->radius) : 0.0f;
}

f32 SceneEntry::Radius() const {
  const auto *self = Self<SceneEntry_t>();
  return self ? static_cast<f32>(self->radius) : 0.0f;
}

u32 SceneEntry::Runtime() const {
  const auto *self = Self<SceneEntry_t>();
  return self ? static_cast<u32>(self->runtimeRef) : 0;
}

bool SceneEntry::SetRuntime(u32 task) {
  auto *self = Self<SceneEntry_t>();
  if (!self)
    return false;
  self->runtimeRef = task;
  return true;
}

u32 SceneEntry::BlockCount() const {
  const auto *self = Self<SceneEntry_t>();
  return self ? static_cast<u32>(self->blockCount) : 0;
}

SceneBlock SceneEntry::FirstBlock() const {
  const auto *self = Self<SceneEntry_t>();
  return SceneBlock(self ? static_cast<u32>(self->blocks) : 0);
}

SceneEntry SceneEntry::Next() const {
  const auto *self = Self<SceneEntry_t>();
  return SceneEntry(self ? static_cast<u32>(self->next) : 0);
}

bool SceneEntry::SetNext(u32 entry) {
  auto *self = Self<SceneEntry_t>();
  if (!self)
    return false;
  self->next = entry;
  return true;
}

SceneEntry SceneFile::FirstEntry() const {
  const auto *self = Self<SceneHeader_t>();
  return SceneEntry(self ? static_cast<u32>(self->entryPool) : 0);
}

bool SceneFile::SetFirstEntry(u32 entry) {
  auto *self = Self<SceneHeader_t>();
  if (!self)
    return false;
  self->entryPool = entry;
  return true;
}

u32 SceneFile::AreaBGM() const {
  const auto *self = Self<SceneHeader_t>();
  return self ? static_cast<u32>(self->areaBGM) : 0;
}

u32 SceneBlock::CodeStart() const {
  const auto *self = Self<SceneBlock_t>();
  return self ? static_cast<u32>(self->bytecode) : 0;
}

u32 SceneBlock::CodeSize() const {
  const auto *self = Self<SceneBlock_t>();
  return self ? static_cast<u32>(self->bytecodeSize) : 0;
}

u32 SearchPoint::Index() const {
  const auto *self = Self<SearchPoint_t>();
  return self ? static_cast<u32>(self->index) : 0;
}

std::string SearchPoint::DisplayName() const {
  const auto *self = Self<SearchPoint_t>();
  if (!self)
    return {};
  std::u16string name;
  for (const be_u16 &unit : self->dispName) {
    const u16 value = unit;
    if (!value)
      break;
    name.push_back(static_cast<char16_t>(value));
  }
  return rex::string::ToUTF8(name);
}

f32 SearchPoint::Yaw() const {
  const auto *self = Self<SearchPoint_t>();
  return self ? static_cast<f32>(self->yaw) : 0.0f;
}

Vec3 SearchPoint::Size() const {
  const auto *self = Self<SearchPoint_t>();
  if (!self)
    return {};
  return Vec3{static_cast<f32>(self->size[0]), static_cast<f32>(self->size[1]),
              static_cast<f32>(self->size[2])};
}

bool SearchPoint::SetPosition(const Vec3 &position) {
  auto *self = Self<SearchPoint_t>();
  if (!self)
    return false;
  self->x = position[0];
  self->y = position[1];
  self->z = position[2];
  return true;
}

bool SearchPoint::SetYaw(f32 radians) {
  auto *self = Self<SearchPoint_t>();
  if (!self)
    return false;
  self->yaw = radians;
  return true;
}

bool SearchPoint::SetSize(const Vec3 &size) {
  auto *self = Self<SearchPoint_t>();
  if (!self)
    return false;
  for (size_t i = 0; i < size.size(); ++i)
    self->size[i] = size[i];
  return true;
}

Vec3 SearchPoint::Position() const {
  const auto *self = Self<SearchPoint_t>();
  if (!self)
    return {};
  return Vec3{static_cast<f32>(self->x), static_cast<f32>(self->y),
              static_cast<f32>(self->z)};
}

i32 SearchPoint::Flag() const {
  const auto *self = Self<SearchPoint_t>();
  return self ? static_cast<i32>(self->flag) : -1;
}

u32 SearchPoint::Kind() const {
  const auto *self = Self<SearchPoint_t>();
  return self ? static_cast<u32>(self->kind) : 0;
}

u32 SearchPoint::Item() const {
  const auto *self = Self<SearchPoint_t>();
  return self ? static_cast<u32>(self->param) : 0;
}

SearchPointParam SearchPoint::Param() const {
  const auto *self = Self<SearchPoint_t>();
  return static_cast<SearchPointParam>(self ? static_cast<u32>(self->param)
                                            : 0);
}

i32 SearchPoint::ParamNum() const {
  const auto *self = Self<SearchPoint_t>();
  return self ? static_cast<i32>(self->paramNum) : 0;
}

SearchPointTarget SearchPoint::ParamTarget() const {
  const auto *self = Self<SearchPoint_t>();
  return static_cast<SearchPointTarget>(
      self ? static_cast<u32>(self->paramTarget) : 0);
}

} // namespace bd::engine
