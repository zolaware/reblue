/**
 * @file    engine/scene_file.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/scene_file.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <format>
#include <type_traits>
#include <utility>

#include "core/memory_helpers.h"
#include "engine/script_man_task.h"

namespace bd::engine {

namespace {


constexpr int kMinVersion = 20;
constexpr int kVersionBase = 5328;
constexpr int kVersionRadix = 10;
constexpr size_t kVersionTensIndex = 0;
constexpr size_t kVersionUnitsIndex = 2;
constexpr size_t kVersionTenthsIndex = 3;

constexpr u32 kBlockTypeMask = 0xFFFF;
constexpr u32 kBlockTypeNone = 0;

// What the load step sets in autoRunFlags for a block whose bytecode holds a
// record such as close_dialogue, and the factor it turns facing degrees into
// radians with.
constexpr u32 kAutoRunFlagsScripted = 1;
constexpr f32 kDegreesToRadians = 0.017453292f;

constexpr u32 kBehaviorDefault = 1;
constexpr u32 kNpcRenderFlags = 0x80000022;
constexpr u32 kLinkTypeData = 0x10001;

constexpr u32 kEnemyRoams = 0;
constexpr u32 kEnemySpawnFlags = 0x2000;
constexpr f32 kEnemySpawnScale = 80.0f;
constexpr f32 kEnemyInteractionRadius = 80.0f;
constexpr u32 kEnemySpawnMode = 0x10001;
constexpr f32 kEnemyEntryRadius = 40.0f;

// The open step: npc_action on the running entry's own object, action 1,
// flags bit 0 so the record waits for the animation.
constexpr u32 kNpcActionSelf = 0;
constexpr u32 kNpcActionOpen = 1;
constexpr u32 kNpcActionWait = 1;

constexpr u32 kConditionOpEqual = 0;
constexpr u32 kConditionValueZero = 0;
constexpr u32 kFlagSet = 1;

constexpr u32 kSpawnModeAreaShift = 16;
constexpr u32 kSpawnModeModeMask = 0xFFFF;
constexpr u32 kRenderFlagsMovementMask = 0xFF;
constexpr u32 kRenderFlagsPauseShift = 4;

constexpr size_t kMaxBlocksPerEntry = 256;
constexpr size_t kMaxEntriesPerImage = 0x4000;

constexpr u32 kStockTeamWeight = 50;
constexpr u32 kStockMemberWord = 1;
constexpr u32 kTeamBossBit = 0x10000;

static_assert(std::is_trivially_copyable_v<SceneHeader_t>);
static_assert(std::is_trivially_copyable_v<SceneEntry_t>);
static_assert(std::is_trivially_copyable_v<SceneBlock_t>);
static_assert(std::is_trivially_copyable_v<SceneCondition_t>);

struct StoredBlock {
  SceneBlock_t header{};
  std::vector<u8> bytecode;
  std::vector<u8> params;
};

struct StoredEntry {
  SceneEntry_t record{};
  std::vector<StoredBlock> blocks;
};

template <class T> bool ReadRecord(std::span<const u8> image, u64 at, T &out) {
  if (at > image.size() || sizeof(T) > image.size() - at)
    return false;
  std::memcpy(&out, image.data() + at, sizeof(T));
  return true;
}

template <class T> void Append(std::vector<u8> &out, const T &record) {
  const size_t at = out.size();
  out.resize(at + sizeof(T));
  std::memcpy(out.data() + at, &record, sizeof(T));
}

void AppendWord(std::vector<u8> &out, u32 word) {
  const be_u32 value = word;
  Append(out, value);
}

u32 StoredBlockBytes(const StoredBlock &block) {
  return static_cast<u32>(sizeof(SceneBlock_t) + block.bytecode.size() +
                          block.params.size());
}

SceneImageEntry Describe(const StoredEntry &stored) {
  const SceneEntry_t &r = stored.record;
  SceneImageEntry entry;
  entry.id = r.id;
  const char *end = std::find(r.name, r.name + sizeof(r.name), '\0');
  entry.name.assign(r.name, static_cast<size_t>(end - r.name));
  entry.type = static_cast<SceneEntryType>(static_cast<u32>(r.type));
  entry.x = r.x;
  entry.y = r.y;
  entry.z = r.z;
  entry.facing = r.facing;
  entry.radius = r.radius;
  return entry;
}

// bdScriptEvaluateConditions skips the chapter test when chapterMin is -1.
bool HasChapterTest(const SceneBlock_t &h) {
  return static_cast<u32>(static_cast<i32>(h.chapterMin)) != kSceneAllChapters;
}

template <class It> It FindEntry(It first, It last, u32 id) {
  return std::find_if(first, last, [id](const StoredEntry &e) {
    return static_cast<u32>(e.record.id) == id;
  });
}

// The bytes of the init section a block opens with, from its init_begin record
// through its init_end record. Zero when the block does not start with one or
// the section never ends.
u32 InitSectionBytes(const std::vector<u8> &bytecode) {
  size_t at = 0;
  ScriptOpRecord_t record{};
  while (ReadRecord(bytecode, at, record)) {
    const u32 opcode = record.opcode;
    const u32 size = record.size;
    if (at == 0 && opcode != static_cast<u32>(SceneOp::InitBegin))
      return 0;
    if (size < sizeof(ScriptOpRecord_t) || size % sizeof(u32) != 0 ||
        size > bytecode.size() - at)
      return 0;
    at += size;
    if (opcode == static_cast<u32>(SceneOp::InitEnd))
      return static_cast<u32>(at);
  }
  return 0;
}

SceneCondition LocalIsZero(u32 local) {
  return {kSceneConditionVariable, local, kConditionOpEqual,
          kConditionValueZero};
}

SceneImageBlock SetVariableBlock(u32 local, SceneBlockType type) {
  SceneImageBlock block;
  block.conditions[0] = LocalIsZero(local);
  block.blockType = static_cast<u32>(type);
  return block;
}

SceneImageEntry EntryOf(const DefinedEntry &e, SceneEntryType type,
                        const char *label) {
  SceneImageEntry entry;
  entry.id = e.id;
  entry.name = std::format("{} {}", label, e.id);
  entry.type = type;
  entry.x = e.definition.x;
  entry.y = e.definition.y;
  entry.z = e.definition.z;
  return entry;
}

SceneImageEntry NpcEntryOf(const DefinedEntry &e) {
  SceneImageEntry entry = EntryOf(e, SceneEntryType::Spawn, "Lua npc");
  entry.facing = e.definition.facing;
  return entry;
}

SceneImageBlock NpcBlockOf(const DefinedEntry &e) {
  SceneImageBlock talk;
  talk.renderFlags = kNpcRenderFlags;
  talk.blockType = static_cast<u32>(SceneBlockType::Confirm);
  talk.typeData = e.definition.model;
  if (e.definition.movement.mode != SceneMoveMode::Stand) {
    talk.renderFlags = e.definition.movement.RenderFlags(kNpcRenderFlags);
    talk.spawnMode = e.definition.movement.SpawnMode();
    talk.interactionRadius = e.definition.movement.radius;
  }
  SceneImage::AppendRecord(talk.bytecode, SceneOp::CloseDialogue,
                           {SceneImage::kNoOperand, SceneImage::kNoOperand});
  return talk;
}

SceneEntry_t EntryRecord(const SceneImageEntry &entry) {
  SceneEntry_t record{};
  record.id = entry.id;
  const size_t nameLength =
      std::min(entry.name.size(), sizeof(SceneEntry_t::name) - 1);
  std::memcpy(record.name, entry.name.data(), nameLength);
  record.type = static_cast<u32>(entry.type);
  record.x = entry.x;
  record.y = entry.y;
  record.z = entry.z;
  record.facing = entry.facing;
  record.radius = entry.radius;
  return record;
}

StoredBlock BlockRecord(const SceneImageBlock &source) {
  StoredBlock block;
  SceneBlock_t &h = block.header;
  h.chapterMin = static_cast<i32>(source.chapterMin);
  h.chapterMax = static_cast<i32>(source.chapterMax);
  for (u32 i = 0; i < kSceneConditionCount; ++i) {
    h.conditions[i].type = source.conditions[i].type;
    h.conditions[i].operand = source.conditions[i].operand;
    h.conditions[i].op = source.conditions[i].op;
    h.conditions[i].value = source.conditions[i].value;
  }
  h.encounterMode = source.encounterMode;
  h.spawnFlags = source.spawnFlags;
  h.spawnScale = source.spawnScale;
  h.renderFlags = source.renderFlags;
  h.behaviorMode = static_cast<i32>(source.behaviorMode);
  h.interactionRadius = source.interactionRadius;
  h.blockType = source.blockType;
  h.typeData = source.typeData;
  h.spawnMode = source.spawnMode;
  for (u32 word : source.bytecode)
    AppendWord(block.bytecode, word);
  return block;
}

SceneImageBlock BlockOf(const StoredBlock &stored) {
  const SceneBlock_t &h = stored.header;
  SceneImageBlock block;
  block.chapterMin = static_cast<u32>(static_cast<i32>(h.chapterMin));
  block.chapterMax = static_cast<u32>(static_cast<i32>(h.chapterMax));
  for (u32 i = 0; i < kSceneConditionCount; ++i)
    block.conditions[i] = {static_cast<u32>(h.conditions[i].type),
                           static_cast<u32>(h.conditions[i].operand),
                           static_cast<u32>(h.conditions[i].op),
                           static_cast<u32>(h.conditions[i].value)};
  block.encounterMode = h.encounterMode;
  block.spawnFlags = h.spawnFlags;
  block.spawnScale = h.spawnScale;
  block.renderFlags = h.renderFlags;
  block.behaviorMode = static_cast<u32>(static_cast<i32>(h.behaviorMode));
  block.interactionRadius = h.interactionRadius;
  block.blockType = h.blockType;
  block.typeData = h.typeData;
  block.spawnMode = h.spawnMode;
  block.bytecode.resize(stored.bytecode.size() / sizeof(u32));
  for (size_t i = 0; i < block.bytecode.size(); ++i) {
    be_u32 word;
    std::memcpy(&word, stored.bytecode.data() + i * sizeof(u32), sizeof(u32));
    block.bytecode[i] = word;
  }
  return block;
}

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

struct SceneImage::Layout {
  SceneHeader_t header{};
  std::vector<StoredEntry> entries;
  std::vector<u8> tail; // the waypoint section, moved as it is
};

SceneImage::SceneImage(std::unique_ptr<Layout> layout)
    : layout_(std::move(layout)) {}
SceneImage::SceneImage(SceneImage &&) noexcept = default;
SceneImage &SceneImage::operator=(SceneImage &&) noexcept = default;
SceneImage::~SceneImage() = default;

bool SceneImage::SupportedVersion(std::span<const u8> image) {
  if (image.size() < sizeof(SceneHeader_t))
    return false;
  const int tens = static_cast<i8>(image[kVersionTensIndex]);
  const int units = static_cast<i8>(image[kVersionUnitsIndex]);
  const int tenths = static_cast<i8>(image[kVersionTenthsIndex]);
  return (tens * kVersionRadix + units) * kVersionRadix + tenths -
             kVersionBase >=
         kMinVersion;
}

std::optional<SceneImage> SceneImage::Parse(std::span<const u8> image) {
  if (!SupportedVersion(image))
    return std::nullopt;

  auto layout = std::make_unique<Layout>();
  if (!ReadRecord(image, 0, layout->header))
    return std::nullopt;

  const u32 poolSize = layout->header.entryPoolSize;
  const u32 base = layout->header.entryPool;
  const u32 waypointOffset = layout->header.waypoints;

  if (base == 0) {
    if (poolSize != 0)
      return std::nullopt;
  } else {
    if (base != sizeof(SceneHeader_t) ||
        poolSize % sizeof(SceneEntry_t) != 0 ||
        static_cast<u64>(base) + poolSize > image.size())
      return std::nullopt;
    const size_t capacity = poolSize / sizeof(SceneEntry_t);
    if (capacity > kMaxEntriesPerImage)
      return std::nullopt;

    u32 rel = 0;
    while (true) {
      if (layout->entries.size() >= capacity ||
          static_cast<u64>(rel) + sizeof(SceneEntry_t) > poolSize)
        return std::nullopt;
      StoredEntry entry;
      if (!ReadRecord(image, static_cast<u64>(base) + rel, entry.record))
        return std::nullopt;
      const u32 next = entry.record.next;
      layout->entries.push_back(std::move(entry));
      if (next == 0)
        break;
      rel = next;
    }
  }

  const u64 scriptBase = sizeof(SceneHeader_t) + poolSize;
  for (StoredEntry &entry : layout->entries) {
    const u32 count = static_cast<u32>(entry.record.blockCount);
    if (count > kMaxBlocksPerEntry)
      return std::nullopt;
    if (count == 0)
      continue;

    u64 pos = scriptBase + static_cast<u32>(entry.record.blocks);
    for (u32 i = 0; i < count; ++i) {
      StoredBlock block;
      if (!ReadRecord(image, pos, block.header))
        return std::nullopt;
      const u64 codeAt = pos + sizeof(SceneBlock_t);
      const u64 paramAt = codeAt + static_cast<u32>(block.header.bytecodeSize);
      const u64 end = paramAt + static_cast<u32>(block.header.paramSize);
      if (end > image.size())
        return std::nullopt;
      const auto code = image.subspan(codeAt, paramAt - codeAt);
      const auto params = image.subspan(paramAt, end - paramAt);
      block.bytecode.assign(code.begin(), code.end());
      block.params.assign(params.begin(), params.end());
      const u32 next = block.header.next;
      entry.blocks.push_back(std::move(block));
      if (i + 1 < count) {
        if (next == 0)
          return std::nullopt;
        pos = scriptBase + next;
      }
    }
  }

  if (waypointOffset != 0) {
    if (waypointOffset < scriptBase || waypointOffset > image.size())
      return std::nullopt;
    const auto tail = image.subspan(waypointOffset);
    layout->tail.assign(tail.begin(), tail.end());
  }

  SceneImage parsed(std::move(layout));
  return parsed;
}

bool SceneImage::RoundTrips(std::span<const u8> image) const {
  const std::vector<u8> written = Write();
  return written.size() == image.size() &&
         std::equal(written.begin(), written.end(), image.begin());
}

u32 SceneImage::AddEntry(const SceneImageEntry &entry,
                         std::span<const SceneImageBlock> blocks) {
  auto &entries = layout_->entries;
  if (entry.id == 0 || blocks.size() > kMaxBlocksPerEntry ||
      entries.size() >= kMaxEntriesPerImage)
    return 0;
  const bool taken =
      std::any_of(entries.begin(), entries.end(), [&](const StoredEntry &e) {
        return static_cast<u32>(e.record.id) == entry.id;
      });
  if (taken)
    return 0;

  StoredEntry added;
  added.record = EntryRecord(entry);
  for (const SceneImageBlock &source : blocks)
    added.blocks.push_back(BlockRecord(source));

  entries.push_back(std::move(added));
  return entry.id;
}

size_t SceneImage::EntryCount() const { return layout_->entries.size(); }

std::vector<SceneImageEntry> SceneImage::Entries() const {
  std::vector<SceneImageEntry> out;
  out.reserve(layout_->entries.size());
  for (const StoredEntry &entry : layout_->entries)
    out.push_back(Describe(entry));
  return out;
}

std::optional<SceneImageEntry> SceneImage::Entry(u32 id) const {
  const auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return std::nullopt;
  return Describe(*it);
}

std::vector<SceneImageBlock> SceneImage::Blocks(u32 id) const {
  std::vector<SceneImageBlock> out;
  const auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return out;
  out.reserve(it->blocks.size());
  for (const StoredBlock &block : it->blocks)
    out.push_back(BlockOf(block));
  return out;
}

bool SceneImage::RemoveEntry(u32 id) {
  auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return false;
  entries.erase(it);
  return true;
}

bool SceneImage::SetPosition(u32 id, f32 x, f32 y, f32 z) {
  auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return false;
  it->record.x = x;
  it->record.y = y;
  it->record.z = z;
  return true;
}

bool SceneImage::SetFacing(u32 id, f32 degrees) {
  auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return false;
  it->record.facing = degrees;
  return true;
}

std::optional<u32> SceneImage::Model(u32 id) const {
  const auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return std::nullopt;
  for (const StoredBlock &block : it->blocks)
    if (static_cast<u32>(block.header.typeData) > 0)
      return static_cast<u32>(block.header.typeData);
  return std::nullopt;
}

bool SceneImage::SetModel(u32 id, u32 model) {
  auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return false;
  bool changed = false;
  for (StoredBlock &block : it->blocks) {
    if (static_cast<u32>(block.header.typeData) == 0)
      continue;
    block.header.typeData = model;
    changed = true;
  }
  return changed;
}

bool SceneImage::SetRadius(u32 id, f32 radius) {
  auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return false;
  it->record.radius = radius;
  return true;
}

std::optional<SceneChapters> SceneImage::Chapters(u32 id) const {
  const auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return std::nullopt;
  for (const StoredBlock &block : it->blocks)
    if (HasChapterTest(block.header))
      return SceneChapters{static_cast<i32>(block.header.chapterMin),
                           static_cast<i32>(block.header.chapterMax)};
  return std::nullopt;
}

bool SceneImage::SetChapters(u32 id, SceneChapters chapters) {
  auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return false;
  bool changed = false;
  for (StoredBlock &block : it->blocks) {
    if (!HasChapterTest(block.header))
      continue;
    const i32 held = static_cast<i32>(block.header.chapterMax);
    const bool open = chapters.to >= kSceneOpenChapterMax &&
                      held >= kSceneOpenChapterMax;
    block.header.chapterMin = chapters.from;
    block.header.chapterMax = open ? held : chapters.to;
    changed = true;
  }
  return changed;
}

size_t SceneImage::ReplaceScripts(u32 id, std::span<const u32> code) {
  auto &entries = layout_->entries;
  const auto it = FindEntry(entries.begin(), entries.end(), id);
  if (it == entries.end())
    return 0;
  size_t replaced = 0;
  for (StoredBlock &block : it->blocks) {
    const auto type = static_cast<SceneBlockType>(
        static_cast<u32>(block.header.blockType) & kBlockTypeMask);
    if (block.bytecode.empty() || type == SceneBlockType::AutoRun)
      continue;
    block.bytecode.resize(InitSectionBytes(block.bytecode));
    for (u32 word : code)
      AppendWord(block.bytecode, word);
    ++replaced;
  }
  return replaced;
}

void SceneImage::AppendRecord(std::vector<u32> &code, SceneOp opcode,
                              std::initializer_list<u32> args) {
  code.push_back(static_cast<u32>(opcode));
  code.push_back(ScriptOpRecord_t::Bytes(args.size()));
  code.insert(code.end(), args.begin(), args.end());
}

bool SceneImage::AddNPC(const DefinedEntry &e) {
  const SceneImageBlock talk = NpcBlockOf(e);
  return AddEntry(NpcEntryOf(e), std::span(&talk, 1)) != 0;
}

bool SceneImage::AddLink(const DefinedEntry &e) {
  SceneImageEntry entry = EntryOf(e, SceneEntryType::Link, "Lua link");
  entry.facing = e.definition.facing;

  SceneImageBlock closed = SetVariableBlock(e.local, SceneBlockType::Confirm);
  closed.typeData = kLinkTypeData;
  AppendRecord(closed.bytecode, SceneOp::NPCAction,
               {kNpcActionSelf, kNpcActionOpen, kNpcActionWait, kNoOperand,
                kNoOperand, kNoOperand});
  AppendRecord(closed.bytecode, SceneOp::SetVariable,
               {e.local, kNoOperand, kNoOperand, kFlagSet, kNoOperand,
                kNoOperand});

  SceneImageBlock open;
  open.behaviorMode = kBehaviorDefault;
  open.blockType = kBlockTypeNone;
  open.typeData = kLinkTypeData;

  const std::array<SceneImageBlock, 2> blocks{std::move(closed),
                                              std::move(open)};
  return AddEntry(entry, blocks) != 0;
}

bool SceneImage::AddZone(const DefinedEntry &e) {
  SceneImageEntry entry = EntryOf(e, SceneEntryType::Zone, "Lua zone");
  entry.radius = e.definition.radius;

  SceneImageBlock block = SetVariableBlock(e.local, SceneBlockType::WalkIn);
  AppendRecord(block.bytecode, SceneOp::SetVariable,
               {e.local, kNoOperand, kNoOperand, kFlagSet, kNoOperand,
                kNoOperand});

  return AddEntry(entry, std::span(&block, 1)) != 0;
}

bool SceneImage::AddEnemy(const DefinedEntry &e) {
  SceneImageEntry entry = EntryOf(e, SceneEntryType::Enemy, "Lua enemy");
  entry.facing = e.definition.facing;
  entry.radius = kEnemyEntryRadius;

  SceneImageBlock block;
  block.encounterMode = kEnemyRoams;
  block.spawnFlags = kEnemySpawnFlags;
  block.spawnScale = kEnemySpawnScale;
  block.interactionRadius = kEnemyInteractionRadius;
  block.blockType = kBlockTypeNone;
  block.typeData = e.definition.team;
  block.spawnMode = kEnemySpawnMode;

  return AddEntry(entry, std::span(&block, 1)) != 0;
}

std::vector<u8> SceneImage::Write() const {
  const auto &entries = layout_->entries;
  const u32 headerBytes = static_cast<u32>(sizeof(SceneHeader_t));
  const u32 entryBytes = static_cast<u32>(sizeof(SceneEntry_t));
  const u32 poolSize = static_cast<u32>(entries.size() * entryBytes);
  const u32 scriptBase = headerBytes + poolSize;

  u32 scriptSize = 0;
  for (const StoredEntry &entry : entries)
    for (const StoredBlock &block : entry.blocks)
      scriptSize += StoredBlockBytes(block);

  SceneHeader_t header = layout_->header;
  header.entryPoolSize = poolSize;
  header.scriptSize = scriptSize;
  header.entryPool = entries.empty() ? 0 : headerBytes;
  header.waypoints = layout_->tail.empty() ? 0 : scriptBase + scriptSize;

  std::vector<u8> pool;
  std::vector<u8> script;
  pool.reserve(poolSize);
  script.reserve(scriptSize);

  for (size_t i = 0; i < entries.size(); ++i) {
    const StoredEntry &entry = entries[i];
    const u32 count = static_cast<u32>(entry.blocks.size());
    SceneEntry_t record = entry.record;
    record.blockCount = static_cast<i32>(count);
    record.blocks = count ? static_cast<u32>(script.size()) : 0;
    record.next =
        i + 1 < entries.size() ? static_cast<u32>((i + 1) * entryBytes) : 0;
    Append(pool, record);

    for (u32 j = 0; j < count; ++j) {
      const StoredBlock &block = entry.blocks[j];
      const u32 codeAt = static_cast<u32>(script.size() + sizeof(SceneBlock_t));
      const u32 paramAt = codeAt + static_cast<u32>(block.bytecode.size());
      const u32 end = paramAt + static_cast<u32>(block.params.size());

      SceneBlock_t h = block.header;
      h.bytecodeSize = static_cast<u32>(block.bytecode.size());
      h.paramSize = static_cast<u32>(block.params.size());
      h.bytecode = block.bytecode.empty() ? 0 : codeAt;
      h.params = block.params.empty() ? 0 : paramAt;
      h.next = j + 1 < count ? end : 0;
      Append(script, h);
      script.insert(script.end(), block.bytecode.begin(), block.bytecode.end());
      script.insert(script.end(), block.params.begin(), block.params.end());
    }
  }

  std::vector<u8> out;
  out.reserve(sizeof(SceneHeader_t) + pool.size() + script.size() +
              layout_->tail.size());
  Append(out, header);
  out.insert(out.end(), pool.begin(), pool.end());
  out.insert(out.end(), script.begin(), script.end());
  out.insert(out.end(), layout_->tail.begin(), layout_->tail.end());
  return out;
}

std::vector<u8> SceneImage::WriteLinkedNPC(const DefinedEntry &e, u32 base) {
  SceneImageEntry entry = NpcEntryOf(e);
  entry.facing *= kDegreesToRadians;
  const StoredBlock block = BlockRecord(NpcBlockOf(e));
  const u32 blockAt = base + static_cast<u32>(sizeof(SceneEntry_t));
  const u32 codeAt = blockAt + static_cast<u32>(sizeof(SceneBlock_t));

  SceneEntry_t record = EntryRecord(entry);
  record.blockCount = 1;
  record.blocks = blockAt;

  SceneBlock_t h = block.header;
  h.autoRunFlags = kAutoRunFlagsScripted;
  h.bytecodeSize = static_cast<u32>(block.bytecode.size());
  h.bytecode = codeAt;

  std::vector<u8> out;
  out.reserve(kLinkedNPCBytes);
  Append(out, record);
  Append(out, h);
  out.insert(out.end(), block.bytecode.begin(), block.bytecode.end());
  return out;
}

TeamImage::TeamImage(std::vector<SceneTeam> teams) : teams_(std::move(teams)) {}

u32 TeamImage::AddTeam(std::span<const u32> enemies) {
  SceneTeam team;
  team.weight = kStockTeamWeight;
  for (size_t i = 0; i < enemies.size(); ++i)
    team.enemies.push_back({enemies[i], static_cast<u32>(i), kStockMemberWord});
  teams_.push_back(std::move(team));
  return static_cast<u32>(teams_.size() - 1);
}

std::vector<u8> TeamImage::Write() const {
  const u32 teamCount = static_cast<u32>(teams_.size());
  const u32 headerBytes = static_cast<u32>(sizeof(TeamFileHeader_t));
  const u32 teamBytes = static_cast<u32>(sizeof(TeamRecord_t));
  const u32 memberBytes = static_cast<u32>(sizeof(TeamMemberRecord_t));
  const u32 memberArea = headerBytes + teamCount * teamBytes;

  std::vector<u8> out;
  TeamFileHeader_t header{};
  header.teamCount = teamCount;
  header.firstTeam = teamCount ? headerBytes : 0u;
  Append(out, header);

  u32 member = 0;
  for (u32 i = 0; i < teamCount; ++i) {
    TeamRecord_t record{};
    record.firstMember = memberArea + member;
    record.nextTeam = i + 1 < teamCount ? headerBytes + (i + 1) * teamBytes : 0u;
    record.weight = teams_[i].weight;
    Append(out, record);
    member += static_cast<u32>(teams_[i].enemies.size()) * memberBytes;
  }

  member = 0;
  for (const SceneTeam &team : teams_) {
    for (size_t i = 0; i < team.enemies.size(); ++i) {
      const SceneTeamEnemy &enemy = team.enemies[i];
      member += memberBytes;
      TeamMemberRecord_t record{};
      record.enemy = enemy.enemy >= kEnemyBossIdBase
                         ? kTeamBossBit | (enemy.enemy - kEnemyBossIdBase)
                         : enemy.enemy;
      record.unknown04 = enemy.unknown04;
      record.slot = enemy.slot;
      record.nextMember = i + 1 < team.enemies.size() ? member : 0u;
      Append(out, record);
    }
  }
  return out;
}

} // namespace bd::engine
