/**
 * @file    engine/gmk/gimmicks_stage.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/gmk/gimmicks_stage.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <set>
#include <utility>

#include "core/memory_helpers.h"
#include "engine/gmk/item_set.h"
#include "engine/script/script_vars.h"
#include "engine/state_layout.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

constexpr u32 kFlagDumpThreshold = 8;

constexpr u32 kMaxSearchPoints = 1024;
constexpr u32 kMaxFlagListCount = 4096;

constexpr u32 kAreaDivisor = 100;
constexpr u32 kSceneAreaModulus = 10000;
constexpr u32 kIndoorAreaScale = 10000;

constexpr size_t kItemSetParams = 2;

constexpr size_t kSearchNameColumn = 1;
constexpr size_t kSearchFlagColumn = 11;
constexpr size_t kSearchTypeColumn = 12;
constexpr size_t kSearchItemColumn = 13;
constexpr size_t kSearchDeleteColumn = 20;
constexpr std::string_view kSearchDeleteMark = "#";
constexpr std::array<std::string_view, kSearchKindCount> kSearchTypeNames{
    "NONE", "MESS", "ITEM", "GOLD", "HEAL", "DAMG",
    "STAT", "MEDL", "LOCK", "KUSA", "PARA"};

struct StockPaths {
  std::string scene;
  std::string search;
  std::string info;

  static std::optional<StockPaths> Of(AreaCategory category, u32 combinedNum);
  static std::optional<std::vector<u8>> Read(const std::string &path);
};

std::optional<StockPaths> StockPaths::Of(AreaCategory category,
                                         u32 combinedNum) {
  const u32 area = combinedNum / kAreaDivisor % kSceneAreaModulus;
  const u32 sub = combinedNum % kAreaDivisor;
  const u32 number = static_cast<u32>(category);
  switch (category) {
  case AreaCategory::Bg:
    return StockPaths{
        std::format("script\\town\\sc{:02}_{:04}_{:02}.rpj", number, area, sub),
        std::format("script\\town\\bg{:02}_it{:02}.csv", area, sub),
        std::format("script\\town\\bg{:02}_itinfo.csv", area)};
  case AreaCategory::Dg:
    return StockPaths{
        std::format("script\\dungeon\\sc{:02}_{:04}_{:02}.rpj", number, area,
                    sub),
        std::format("script\\dungeon\\dg{:02}_it{:02}.csv", area, sub),
        std::format("script\\dungeon\\dg{:02}_itinfo.csv", area)};
  case AreaCategory::Bi: {
    const u32 building = combinedNum / kIndoorAreaScale;
    const char room = static_cast<char>('a' + area % kAreaDivisor);
    return StockPaths{
        std::format("script\\indoor\\sc{:02}_{:04}_{:02}.rpj", number, area,
                    sub),
        std::format("script\\indoor\\bi{:02}_it{}{:02}.csv", building, room,
                    sub),
        std::format("script\\indoor\\bi{:02}_itinfo.csv", building)};
  }
  default:
    return std::nullopt;
  }
}

std::optional<std::vector<u8>> StockPaths::Read(const std::string &path) {
  const vfs::Key key = vfs::Key::FromRelative(path);
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  if (std::optional<vfs::ReadResult> hit = files.Read(key))
    return std::move(hit->bytes);
  if (std::optional<vfs::ReadResult> hit = files.ReadShipped(key))
    return std::move(hit->bytes);
  return std::nullopt;
}

} // namespace

std::vector<FlagEntry> FlagList::Entries(bool withColor) const {
  std::vector<FlagEntry> out;
  const auto *list = mem::try_at<const FlagList_t>(address_);
  if (!list)
    return out;

  const u32 count = static_cast<u32>(list->count);
  const u32 ids = static_cast<u32>(list->ids);
  const u32 colors = static_cast<u32>(list->colors);
  if (!count || count > kMaxFlagListCount || !ids)
    return out;

  out.reserve(count);
  for (u32 i = 0; i < count; ++i) {
    const u32 offset = i * sizeof(u32);
    const auto *id = mem::try_at<const be_u32>(ids + offset);
    if (!id)
      break;
    FlagEntry entry;
    entry.flag = static_cast<u32>(*id);
    if (withColor && colors)
      entry.color = mem::try_load<u32>(colors + offset);
    out.push_back(entry);
  }
  return out;
}

bool PointRow::IsTrackable() const { return opensAt != 0 || flag != kNoFlag; }

bool PointRow::IsCollected(const ScriptVars &vars) const {
  if (opensAt)
    return vars.Global(flag) >= opensAt;
  return vars.Flag(flag) != 0;
}

u32 PointRow::Value(const ScriptVars &vars) const {
  return opensAt ? vars.Global(flag) : vars.Flag(flag);
}

bool PointRow::IsSearchLocation() const {
  return opensAt == 0 && flag <= ScriptVars::kFlagMax &&
         (kind == GimmickKind::Nothing || kind == GimmickKind::Item ||
          kind == GimmickKind::Gold || kind == GimmickKind::Medal);
}

ItemLocationKey PointRow::Location(std::string_view stem) const {
  ItemLocationKey out;
  out.key = std::format("{}/search/{}", stem, flag);
  out.source = ItemSource::kSearchPoint;
  out.map = std::string(stem);
  out.flag = flag;
  out.item = item;
  out.kind = static_cast<u32>(kind);
  return out;
}

i32 PointRow::CellNumber(const std::vector<std::string> &cells,
                         size_t column) {
  if (column >= cells.size())
    return 0;
  const std::string_view cell = cells[column];
  const size_t first = cell.find_first_not_of(' ');
  if (first == std::string_view::npos)
    return 0;
  i32 value = 0;
  const char *begin = cell.data() + first;
  const char *start = *begin == '+' ? begin + 1 : begin;
  std::from_chars(start, cell.data() + cell.size(), value);
  return value;
}

std::vector<PointRow> PointRow::FromSearchTable(std::span<const u8> bytes) {
  std::vector<PointRow> out;
  const vfs::TableText table = vfs::TableText::Decode(bytes);
  const std::vector<std::string_view> rows = table.Rows();
  for (size_t r = 1; r < rows.size() && out.size() < kMaxSearchPoints; ++r) {
    const std::vector<std::string> cells = vfs::TableText::Cells(rows[r]);
    if (cells.size() <= kSearchNameColumn ||
        cells[kSearchNameColumn].empty() ||
        (cells.size() > kSearchDeleteColumn &&
         cells[kSearchDeleteColumn] == kSearchDeleteMark))
      continue;
    u32 kind = 0;
    if (cells.size() > kSearchTypeColumn) {
      const auto it =
          std::find(kSearchTypeNames.begin(), kSearchTypeNames.end(),
                    cells[kSearchTypeColumn]);
      if (it != kSearchTypeNames.end())
        kind = static_cast<u32>(it - kSearchTypeNames.begin());
    }
    const i32 flag = CellNumber(cells, kSearchFlagColumn);
    if (flag > static_cast<i32>(kNoFlag))
      continue;
    PointRow row;
    row.flag = flag < 0 ? kNoFlag : static_cast<u32>(flag);
    row.kind = static_cast<GimmickKind>(kind);
    if (row.kind == GimmickKind::Item)
      row.item = static_cast<u32>(CellNumber(cells, kSearchItemColumn));
    out.push_back(row);
  }
  return out;
}

ItemLocationKey ChestRow::Location(std::string_view stem) const {
  ItemLocationKey out;
  out.key = std::format("{}/chest/{}", stem, entryId);
  out.source = ItemSource::kChest;
  out.map = std::string(stem);
  out.entry = entryId;
  out.var = flag + kSceneGlobalBase;
  out.value = opensAt;
  out.item = item;
  return out;
}

std::optional<ExitKind> Gimmicks::Stage::ExitKindOf(const SceneBlock &block) {
  ExitKind kind = ExitKind::WalkIn;
  switch (block.Type()) {
  case SceneBlockType::WalkIn: kind = ExitKind::WalkIn; break;
  case SceneBlockType::Confirm: kind = ExitKind::Confirm; break;
  default: return std::nullopt;
  }
  if (!block.CodeSize())
    return std::nullopt;
  bool changesMap = false;
  block.ForEachInstruction([&changesMap](const SceneInstruction &ins) {
    const auto op = static_cast<SceneOp>(ins.opcode);
    changesMap = changesMap || op == SceneOp::MapChange ||
                 op == SceneOp::DownloadMapChange;
  });
  return changesMap ? std::optional<ExitKind>(kind) : std::nullopt;
}

void Gimmicks::Stage::AddExitBlocks(const SceneEntry &entry) {
  SceneBlock block = entry.FirstBlock();
  for (u32 n = 0; block && n < EntryFacts::kMaxBlocks; ++n) {
    if (const std::optional<ExitKind> kind = ExitKindOf(block))
      exitBlocks.emplace(block.Address(), *kind);
    block = block.Next();
  }
}

void Gimmicks::Stage::Classify(const std::vector<EntryFacts> &entries,
                               const std::vector<FlagEntry> &chestList) {
  std::set<u32> chestFlags;
  for (const FlagEntry &e : chestList)
    chestFlags.insert(e.flag);

  for (const EntryFacts &facts : entries) {
    if (facts.type != SceneEntryType::Link || !facts.hasLiveGive ||
        facts.assigned.empty())
      continue;

    u32 flag = facts.assigned.begin()->first;
    for (u32 gate : facts.gates) {
      if (facts.assigned.count(gate)) {
        flag = gate;
        break;
      }
    }
    if (chestFlags.count(flag) || facts.IsChest()) {
      chestFlags.insert(flag);
      continue;
    }

    PointRow row;
    row.flag = flag;
    row.kind = facts.firstLiveGive;
    row.opensAt = facts.OpensAt(flag);
    row.pos = facts.pos;
    points.push_back(row);
  }

  for (u32 flag : chestFlags) {
    const EntryFacts *placed = nullptr;
    for (const EntryFacts &facts : entries) {
      if (facts.anyGive && facts.sets.count(flag))
        placed = &facts;
    }
    if (!placed)
      continue;
    ChestRow row;
    row.entryId = placed->id;
    row.flag = flag;
    row.opensAt = placed->OpensAt(flag);
    row.pos = placed->pos;
    if (placed->firstAdd == GimmickKind::Item)
      row.item = placed->firstAddItem;
    chests.push_back(row);
  }
}

void Gimmicks::Stage::AddScripts(const std::vector<EntryAdds> &entries) {
  for (const EntryAdds &entry : entries) {
    const bool chest =
        std::any_of(chests.begin(), chests.end(), [&entry](const ChestRow &c) {
          return c.entryId == entry.entryId;
        });
    if (chest)
      continue;
    for (const EntryAdd &add : entry.adds)
      scripts.push_back(add.Location(stem, entry.entryId));
  }
}

std::vector<ItemLocationKey> Gimmicks::Stage::Locations() const {
  std::vector<ItemLocationKey> out;
  for (const ChestRow &c : chests)
    out.push_back(c.Location(stem));
  for (const PointRow &p : points)
    if (p.IsSearchLocation())
      out.push_back(p.Location(stem));
  out.insert(out.end(), scripts.begin(), scripts.end());
  return out;
}

void Gimmicks::Stage::ApplyItemSets(std::vector<SceneImageBlock> &blocks) {
  for (SceneImageBlock &block : blocks) {
    std::vector<u32> &code = block.bytecode;
    ItemSet set;
    for (size_t word = 0; code.size() - word >= kScriptOpHeaderWords;) {
      const u32 size = code[word + kScriptOpSizeWord];
      if (size < sizeof(ScriptOpRecord_t) || size % sizeof(u32) != 0 ||
          size / sizeof(u32) > code.size() - word)
        break;
      const size_t params = ScriptOpRecord_t::ArgCount(size);
      u32 &opcode = code[word];
      const auto op = static_cast<SceneOp>(opcode);
      if (op == SceneOp::QuestPatch) {
        set = params ? ItemSet::Find(code[word + kScriptOpHeaderWords])
                     : ItemSet();
      } else if (set && params >= kItemSetParams &&
                 (op == SceneOp::GiveItem || op == SceneOp::GiveGold ||
                  op == SceneOp::GiveMedal)) {
        u32 *args = &code[word + kScriptOpHeaderWords];
        const u32 item = set.Item();
        if (item == ItemSet::kGold || item == ItemSet::kMedals) {
          opcode = static_cast<u32>(item == ItemSet::kGold
                                        ? SceneOp::GiveGold
                                        : SceneOp::GiveMedal);
          args[0] = EntryAdd::kGiveAmountAdd;
        } else {
          opcode = static_cast<u32>(SceneOp::GiveItemSpecial);
          args[0] = item;
        }
        args[1] = set.Count();
      }
      word += size / sizeof(u32);
    }
  }
}

Gimmicks::Stage Gimmicks::Stage::From(const Script &script,
                                      const std::string &stem) {
  Stage stage;
  stage.script = script;
  stage.stem = stem;

  const u32 pointCount = std::min(script.SearchPointCount(), kMaxSearchPoints);
  for (u32 i = 0; i < pointCount; ++i) {
    const SearchPoint point = script.SearchPointAt(i);
    if (!point)
      break;
    const u32 kind = point.Kind();
    if (kind >= kSearchKindCount)
      continue;
    const i32 flag = point.Flag();
    if (flag > static_cast<i32>(PointRow::kNoFlag))
      continue;
    PointRow row;
    row.flag = flag < 0 ? PointRow::kNoFlag : static_cast<u32>(flag);
    row.kind = static_cast<GimmickKind>(kind);
    row.pos = point.Position();
    if (row.kind == GimmickKind::Item)
      row.item = point.Item();
    stage.points.push_back(row);
  }

  std::vector<EntryFacts> entries;
  std::vector<EntryAdds> adds;
  SceneEntry entry = script.Scene().FirstEntry();
  for (u32 n = 0; entry && n < kMaxEntries; ++n) {
    entries.push_back(EntryFacts::From(entry));
    adds.push_back(EntryAdds::From(entry));
    const SceneEntryType type = entry.Type();
    if (type == SceneEntryType::Box || type == SceneEntryType::Zone)
      stage.exitEntries.push_back(entry);
    stage.AddExitBlocks(entry);
    entry = entry.Next();
  }
  if (stage.exitBlocks.empty())
    stage.exitEntries.clear();

  const std::vector<FlagEntry> barrierList =
      FlagList(addr::kBarrierFlagList).Entries(true);

  stage.Classify(entries, FlagList(addr::kChestFlagList).Entries(false));
  stage.AddScripts(adds);

  for (const FlagEntry &barrier : barrierList) {
    const EntryFacts *placed = nullptr;
    bool placedGives = false;
    for (const EntryFacts &facts : entries) {
      if (!facts.sets.count(barrier.flag))
        continue;
      if (!facts.anyGive && facts.sets.size() > kFlagDumpThreshold)
        continue;
      if (placedGives && !facts.anyGive)
        continue;
      placed = &facts;
      placedGives = facts.anyGive;
    }
    if (!placed)
      continue;
    BarrierRow row;
    row.flag = barrier.flag;
    row.color = barrier.color < kBarrierColorCount
                    ? static_cast<BarrierColor>(barrier.color)
                    : BarrierColor::Blue;
    row.pos = placed->pos;
    stage.barriers.push_back(row);
  }
  return stage;
}

std::optional<Gimmicks::Stage>
Gimmicks::Stage::FromStock(const std::string &stem, AreaCategory category,
                           u32 combinedNum,
                           const std::vector<FlagEntry> &chestList) {
  const std::optional<StockPaths> paths = StockPaths::Of(category, combinedNum);
  if (!paths)
    return std::nullopt;
  const std::optional<std::vector<u8>> scene = StockPaths::Read(paths->scene);
  const std::optional<SceneImage> image =
      scene ? SceneImage::Parse(*scene) : std::nullopt;
  if (!image)
    return std::nullopt;

  Stage stage;
  stage.stem = stem;
  if (StockPaths::Read(paths->info))
    if (const std::optional<std::vector<u8>> table =
            StockPaths::Read(paths->search))
      stage.points = PointRow::FromSearchTable(*table);

  std::vector<EntryFacts> entries;
  std::vector<EntryAdds> adds;
  for (const SceneImageEntry &entry : image->Entries()) {
    std::vector<SceneImageBlock> blocks = image->Blocks(entry.id);
    ApplyItemSets(blocks);
    entries.push_back(EntryFacts::From(entry, blocks));
    adds.push_back(EntryAdds::From(entry.id, blocks));
  }

  stage.Classify(entries, chestList);
  stage.AddScripts(adds);
  return stage;
}

} // namespace bd::engine
