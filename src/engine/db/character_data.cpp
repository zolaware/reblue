/**
 * @file    engine/db/character_data.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/kernel/types/memory.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/string/text.h>

#include "core/memory_helpers.h"
#include "engine/db/database_file.h"

REX_IMPORT(__imp__std__vector_NamelistChrRow_t__Insert, NamelistChrInsert,
           void(u32, u64, u32, u32));
REX_IMPORT(__imp__std__vector_IdChrModelRow_t__Insert, IdChrModelInsert,
           void(u32, u64, u32, u32));
REX_IMPORT(__imp__std__vector_CharaModelPack_t__PushBack,
           CharaModelPackPushBack, void(u32, u32));

namespace bd::engine {

namespace {

template <size_t N>
bool SameText(const char (&text)[N], std::string_view wanted) {
  return std::string_view(text, strnlen(text, N)) == wanted;
}

template <size_t N> void PutText(char (&text)[N], std::string_view value) {
  std::memset(text, 0, N);
  std::memcpy(text, value.data(), std::min(value.size(), N - 1));
}

// A vector of rows the engine fills from a character data file, read and
// written in place.
template <typename Row> class RowVector {
public:
  using Vector = rex::kernel::GuestStdVector<
      Row, rex::kernel::GuestStdVectorLayout::kWithAllocator>;

  template <u32 VA>
  explicit RowVector(rex::kernel::GuestGlobal<Vector, VA>) : va_(VA) {}

  u32 Address() const { return va_; }

  // Empty while the table is not loaded.
  MirrorRange Range() const {
    const Vector *rows = mem::try_at<const Vector>(va_);
    const u32 first = rows ? rows->first.GetAddress() : 0;
    const u32 last = rows ? rows->last.GetAddress() : 0;
    if (!first || last < first)
      return {};
    return {first, (last - first) / static_cast<u32>(sizeof(Row))};
  }

  // The address of the first row the test holds, or zero.
  template <typename Test> u32 Find(Test test) const {
    const Vector *rows = mem::try_at<const Vector>(va_);
    const std::optional<rex::kernel::MemoryView> view = mem::view();
    if (!rows || !view)
      return 0;
    const size_t count = rows->size();
    if (count > MirrorCollection::kRowCap)
      return 0;
    for (size_t i = 0; i < count; ++i) {
      const Row *row = rows->TryAt(i, *view);
      if (!row)
        return 0;
      if (test(*row))
        return rows->GetAddress(i);
    }
    return 0;
  }

  // The end position, as the iterator the vector's insert takes.
  u64 End() const {
    const Vector *rows = mem::try_at<const Vector>(va_);
    const u32 end = rows ? rows->last.GetAddress() : 0;
    return (static_cast<u64>(va_) << 32) | end;
  }

  // Writes the row over the live row at va, or when va is zero adds it at
  // the end through insert, which copies it from a heap block.
  template <typename Insert>
  bool Put(u32 va, const Row &row, Insert insert) const {
    if (va) {
      Row *live = mem::try_at<Row>(va);
      if (!live)
        return false;
      *live = row;
      return true;
    }
    const u32 block = mem::TitleAlloc(static_cast<u32>(sizeof(Row)));
    Row *copy = block ? mem::try_at<Row>(block) : nullptr;
    if (!copy)
      return false;
    *copy = row;
    insert(block);
    mem::TitleFree(block);
    return true;
  }

private:
  u32 va_ = 0;
};

template <typename Row, u32 VA>
RowVector(rex::kernel::GuestGlobal<
          rex::kernel::GuestStdVector<
              Row, rex::kernel::GuestStdVectorLayout::kWithAllocator>,
          VA>) -> RowVector<Row>;

MirrorRange IdChrTableRows() {
  return RowVector(addr::kIdChrTableRows).Range();
}

MirrorRange IdChrModelRows() {
  return RowVector(addr::kIdChrModelRows).Range();
}

MirrorRange NamelistChrRows() {
  return RowVector(addr::kNamelistChrRows).Range();
}

std::optional<std::string> IdChrTableDisplayName(const MirrorRecord &row) {
  return GameTables::DisplayName(row.Key());
}

constexpr MirrorCollection kIdChrTable{"id_chr_table", kIdChrTableType,
                                       IdChrTableRows, "chr_id",
                                       "official_name", 0,
                                       {"display_name",
                                        IdChrTableDisplayName}};
constexpr MirrorCollection kIdChrModel{"id_chr_model", kIdChrModelType,
                                       IdChrModelRows, "model_id",
                                       "model_name"};
constexpr MirrorCollection kNamelistChr{"namelist_chr", kNamelistChrType,
                                        NamelistChrRows, "id", "name"};

// bdCrc32: CRC-32 of the id text, polynomial 0x04C11DB7 from the top bit.
u32 ChrIdCrc(std::string_view id) {
  u32 crc = 0xFFFFFFFF;
  for (const char c : id) {
    crc ^= static_cast<u32>(static_cast<u8>(c)) << 24;
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
  }
  return ~crc;
}

} // namespace

std::optional<std::string> GameTables::DisplayName(std::string_view id) {
  if (id.empty())
    return std::nullopt;
  const u32 va = RowVector(addr::kNamelistChrRows)
                     .Find([id](const NamelistChrRow_t &row) {
                       return SameText(row.id, id);
                     });
  if (!va)
    return std::nullopt;
  std::optional<std::string> text = MirrorCollection::WideText(
      va + static_cast<u32>(offsetof(NamelistChrRow_t, name)), kChrNameChars);
  if (text && text->empty())
    return std::nullopt;
  return text;
}

void GameTables::WriteEnemyRows(bool append) {
  const RowVector names(addr::kNamelistChrRows);
  const RowVector models(addr::kIdChrModelRows);
  const RowVector packs(addr::kCharaModelPacks);
  for (size_t i = 0; i < addedEnemies_.size(); ++i) {
    const u32 id = kEnemyAddedFirst + static_cast<u32>(i);
    if (!append && !liveEnemies_.contains(id))
      continue;
    const EnemyDefinition &d = addedEnemies_[i].definition;
    const std::string variant = ZakoId(id);
    const std::string base = ZakoId(d.base);

    const u32 baseName = names.Find(
        [&base](const NamelistChrRow_t &row) { return SameText(row.id, base); });
    if (const NamelistChrRow_t *from =
            baseName ? mem::try_at<const NamelistChrRow_t>(baseName)
                     : nullptr) {
      NamelistChrRow_t row = *from;
      PutText(row.id, variant);
      row.crc = ChrIdCrc(variant);
      if (d.given.contains("name")) {
        const std::u16string wide = rex::string::ToUTF16(d.name);
        for (be_u16 &unit : row.name)
          unit = u16{0};
        for (size_t c = 0; c < wide.size() && c + 1 < kChrNameChars; ++c)
          row.name[c] = static_cast<u16>(wide[c]);
      }
      const u32 at = names.Find([&variant](const NamelistChrRow_t &r) {
        return SameText(r.id, variant);
      });
      names.Put(at, row, [&names](u32 block) {
        NamelistChrInsert(names.Address(), names.End(), 1, block);
      });
    }

    const u32 baseModel = models.Find([&base](const IdChrModelRow_t &row) {
      return SameText(row.modelId, base);
    });
    if (const IdChrModelRow_t *from =
            baseModel ? mem::try_at<const IdChrModelRow_t>(baseModel)
                      : nullptr) {
      IdChrModelRow_t row = *from;
      PutText(row.modelId, variant);
      const u32 at = models.Find([&variant](const IdChrModelRow_t &r) {
        return SameText(r.modelId, variant);
      });
      models.Put(at, row, [&models](u32 block) {
        IdChrModelInsert(models.Address(), models.End(), 1, block);
      });
    }

    const std::string baseModelFile = "model_" + base + ".mdl";
    const std::string variantModelFile = "model_" + variant + ".mdl";
    const u32 basePack =
        packs.Find([&baseModelFile](const CharaModelPack_t &row) {
          return SameText(row.model, baseModelFile);
        });
    const CharaModelPack_t *fromPack =
        basePack ? mem::try_at<const CharaModelPack_t>(basePack) : nullptr;
    CharaModelPack_t pack{};
    PutText(pack.model, variantModelFile);
    if (fromPack)
      std::memcpy(pack.ipk, fromPack->ipk, sizeof(pack.ipk));
    else
      PutText(pack.ipk, base + ".ipk");
    const u32 at = packs.Find([&variantModelFile](const CharaModelPack_t &r) {
      return SameText(r.model, variantModelFile);
    });
    packs.Put(at, pack, [&packs](u32 block) {
      CharaModelPackPushBack(packs.Address(), block);
    });
    liveEnemies_.insert(id);
  }
}

void GameTables::WriteLiveName(const std::string &chrId,
                               const std::optional<std::string> &name) {
  const u32 va = RowVector(addr::kNamelistChrRows)
                     .Find([&chrId](const NamelistChrRow_t &row) {
                       return SameText(row.id, chrId);
                     });
  NamelistChrRow_t *row = va ? mem::try_at<NamelistChrRow_t>(va) : nullptr;
  if (!row)
    return;
  if (!name) {
    const auto stock = stockNames_.find(chrId);
    if (stock != stockNames_.end())
      for (size_t c = 0; c < kChrNameChars; ++c)
        row->name[c] = stock->second[c];
    return;
  }
  if (!stockNames_.contains(chrId)) {
    std::vector<u16> &stock = stockNames_[chrId];
    for (const be_u16 &unit : row->name)
      stock.push_back(static_cast<u16>(unit));
  }
  const std::u16string wide = rex::string::ToUTF16(*name);
  for (size_t c = 0; c < kChrNameChars; ++c)
    row->name[c] = c < wide.size() && c + 1 < kChrNameChars
                       ? static_cast<u16>(wide[c])
                       : u16{0};
}

const MirrorCollection &GameTables::IdChrTable() { return kIdChrTable; }
const MirrorCollection &GameTables::IdChrModel() { return kIdChrModel; }
const MirrorCollection &GameTables::NamelistChr() { return kNamelistChr; }

} // namespace bd::engine
