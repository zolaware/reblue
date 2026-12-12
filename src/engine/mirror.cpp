/**
 * @file    engine/mirror.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/mirror.h"

#include <algorithm>
#include <format>
#include <utility>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/string/text.h>

#include "core/memory_helpers.h"

namespace bd::engine {

namespace {

template <typename T> std::optional<f64> Load(u32 va) {
  const auto *value = mem::try_at<const be<T>>(va);
  if (!value)
    return std::nullopt;
  return static_cast<f64>(static_cast<T>(*value));
}

std::optional<std::string> Narrow(u32 va, u32 cap) {
  if (!mem::try_at<const u8>(va))
    return std::nullopt;
  std::string text = mem::cstr(va, cap);
  for (char &c : text)
    if (static_cast<unsigned char>(c) >= 0x80)
      c = '?';
  return text;
}

constexpr const char *kNoValue = "nil";

std::string NumberText(f64 number, MirrorKind kind) {
  if (kind == MirrorKind::kF32)
    return std::format("{:g}", static_cast<f32>(number));
  return std::format("{}", static_cast<i64>(number));
}

MirrorEntry FieldEntry(u32 row, u32 base, const MirrorField &field,
                       const MirrorCollection &owner, MirrorLabeler label);

MirrorEntry ElementEntry(std::string name, u32 row, u32 va,
                         const MirrorField &field,
                         const MirrorCollection &owner, MirrorLabeler label) {
  MirrorEntry entry;
  entry.name = std::move(name);
  if (field.kind == MirrorKind::kStruct) {
    if (field.element)
      for (const MirrorField &sub : field.element->fields)
        entry.items.push_back(FieldEntry(row, va, sub, owner, label));
    return entry;
  }
  if (MirrorCollection::IsText(field.kind)) {
    std::optional<std::string> text = MirrorCollection::TextAt(va, field);
    entry.value = text ? std::move(*text) : kNoValue;
    return entry;
  }
  const std::optional<f64> number = MirrorCollection::NumberAt(va, field.kind);
  if (!number) {
    entry.value = kNoValue;
    return entry;
  }
  entry.value = NumberText(*number, field.kind);
  if (label && field.kind != MirrorKind::kF32) {
    const std::string word = label(
        owner, field, static_cast<u32>(static_cast<i64>(*number)), row);
    if (!word.empty())
      entry.value = std::format("{} ({})", word, entry.value);
  }
  return entry;
}

MirrorEntry FieldEntry(u32 row, u32 base, const MirrorField &field,
                       const MirrorCollection &owner, MirrorLabeler label) {
  const u32 va = base + field.offset;
  if (field.count == 1)
    return ElementEntry(std::string(field.lua), row, va, field, owner, label);
  MirrorEntry entry;
  entry.name = field.lua;
  entry.value = std::format("[{}]", field.count);
  for (u32 i = 0; i < field.count; ++i) {
    std::string name = std::format("[{}]", i + 1);
    if (field.elementNames && !field.elementNames[i].empty())
      name += std::format(" {}", field.elementNames[i]);
    entry.items.push_back(ElementEntry(std::move(name), row,
                                       va + i * MirrorCollection::ElementSize(field), field,
                                       owner, label));
  }
  return entry;
}

} // namespace

std::string EnumSet::Prefix() const {
  return rex::string::utf8_upper_ascii(name) + "_";
}

std::string EnumSet::Constant(std::string_view member) const {
  const std::string prefix = Prefix();
  std::string upper = rex::string::utf8_upper_ascii(member);
  return upper.starts_with(prefix) ? upper : prefix + upper;
}

const EnumEntry *EnumSet::Named(std::string_view member) const {
  for (const EnumEntry &entry : entries)
    if (entry.name == member)
      return &entry;
  return nullptr;
}

const EnumEntry *EnumSet::Holding(u32 value) const {
  for (const EnumEntry &entry : entries)
    if (entry.value == value)
      return &entry;
  return nullptr;
}

std::string EnumSet::Label(u32 value) const {
  if (!bits) {
    const EnumEntry *entry = Holding(value);
    return entry ? std::string(entry->name) : std::string();
  }
  std::string out;
  for (const EnumEntry &entry : entries) {
    if (!(value & entry.value))
      continue;
    if (!out.empty())
      out += ", ";
    out += entry.name;
  }
  return out;
}

std::string LuaField::Is(std::string_view call, std::string_view name,
                         std::string_view what) {
  return std::format("'{}' of {} is {}", name, call, what);
}

std::string LuaField::NotAFieldMessage(std::string_view call,
                                       std::string_view name) {
  return std::format("'{}' is not a field of {}", name, call);
}

std::string LuaField::KeysMessage(std::string_view call) {
  return std::format("{} takes field names as its keys", call);
}

std::string LuaField::What() const {
  const auto whole = [this] {
    return std::format("a whole number from {} to {}", low, high);
  };
  switch (type) {
  case FieldType::kText:
    return "text";
  case FieldType::kWhole:
    return whole();
  case FieldType::kMember:
  case FieldType::kMembers: {
    if (wholeAllowed || !set)
      return whole();
    std::string text = std::format("a member of {}", set->Prefix());
    if (!numbers.empty()) {
      text += ", or one of the numbers";
      for (const u32 n : numbers)
        text += std::format(" {}", n);
    }
    return text;
  }
  case FieldType::kList:
    return "a list";
  case FieldType::kBlock:
    return "a table";
  case FieldType::kNumber:
    return "a number";
  case FieldType::kRow:
    return std::format("{}a db.{} row or {}",
                       set ? std::format("a member of {}, ", set->Prefix())
                           : std::string(),
                       rows ? rows->Lua() : std::string_view("?"), whole());
  case FieldType::kFunction:
    return "a function";
  case FieldType::kAny:
    return "a value";
  }
  return {};
}

std::string LuaField::Message(std::string_view call) const {
  return Is(call, name, What());
}

std::string LuaField::RangeMessage(std::string_view call) const {
  return Is(call, name,
            std::format("a whole number from {} to {}", low, high));
}

std::string LuaField::SetMessage(std::string_view call) const {
  LuaField members = *this;
  members.wholeAllowed = false;
  members.type = FieldType::kMember;
  return members.Message(call);
}

std::string LuaField::NeedsMemberMessage(std::string_view call) const {
  return std::format("'{}' of {} needs at least one member of {}", name, call,
                     set ? set->Prefix() : std::string("?"));
}

std::optional<std::string> LuaField::CheckWhole(std::string_view call,
                                                i64 value) const {
  if (value < low || value > high)
    return RangeMessage(call);
  return std::nullopt;
}

std::optional<std::string> LuaField::CheckMember(std::string_view call,
                                                 i64 value) const {
  if (set)
    for (const EnumEntry &entry : set->entries)
      if (entry.value == value)
        return std::nullopt;
  if (std::find(numbers.begin(), numbers.end(), value) != numbers.end())
    return std::nullopt;
  if (wholeAllowed)
    return CheckWhole(call, value);
  return SetMessage(call);
}

std::optional<std::string> LuaField::CheckMembers(std::string_view call,
                                                  u32 mask) const {
  if (atLeastOne && mask == 0)
    return NeedsMemberMessage(call);
  return std::nullopt;
}

bool MirrorCollection::IsText(MirrorKind kind) {
  return kind == MirrorKind::kText8 || kind == MirrorKind::kText16 ||
         kind == MirrorKind::kTextPtr8 || kind == MirrorKind::kTextPtr16 ||
         kind == MirrorKind::kLabel;
}

bool MirrorCollection::IsScalar(const MirrorField &field) {
  return field.count == 1 && field.kind != MirrorKind::kStruct;
}

u32 MirrorCollection::ElementSize(const MirrorField &field) {
  switch (field.kind) {
  case MirrorKind::kU16:
  case MirrorKind::kI16:
    return sizeof(u16);
  case MirrorKind::kU32:
  case MirrorKind::kI32:
  case MirrorKind::kF32:
    return sizeof(u32);
  case MirrorKind::kStruct:
    return field.element ? field.element->size : 0;
  case MirrorKind::kText8:
  case MirrorKind::kText16:
  case MirrorKind::kTextPtr8:
  case MirrorKind::kTextPtr16:
  case MirrorKind::kLabel:
    return 0;
  }
  return 0;
}

std::optional<f64> MirrorCollection::NumberAt(u32 va, MirrorKind kind) {
  switch (kind) {
  case MirrorKind::kU16:
    return Load<u16>(va);
  case MirrorKind::kI16:
    return Load<i16>(va);
  case MirrorKind::kU32:
    return Load<u32>(va);
  case MirrorKind::kI32:
    return Load<i32>(va);
  case MirrorKind::kF32:
    return Load<f32>(va);
  case MirrorKind::kText8:
  case MirrorKind::kText16:
  case MirrorKind::kTextPtr8:
  case MirrorKind::kTextPtr16:
  case MirrorKind::kStruct:
  case MirrorKind::kLabel:
    return std::nullopt;
  }
  return std::nullopt;
}

std::optional<std::string> MirrorCollection::TextAt(u32 va,
                                                    const MirrorField &field) {
  switch (field.kind) {
  case MirrorKind::kText8:
    return Narrow(va, field.cap);
  case MirrorKind::kText16:
    return MirrorCollection::WideText(va, field.cap);
  case MirrorKind::kTextPtr8:
  case MirrorKind::kTextPtr16: {
    const auto *pointer = mem::try_at<const be_u32>(va);
    const u32 text = pointer ? static_cast<u32>(*pointer) : 0;
    if (!text)
      return std::nullopt;
    return field.kind == MirrorKind::kTextPtr8
               ? Narrow(text, field.cap)
               : MirrorCollection::WideText(text, field.cap);
  }
  case MirrorKind::kLabel: {
    const auto *word = mem::try_at<const be_u32>(va);
    if (!word || !field.label)
      return std::nullopt;
    std::string text = field.label(static_cast<u32>(*word));
    if (text.empty())
      return std::nullopt;
    return text;
  }
  case MirrorKind::kU16:
  case MirrorKind::kI16:
  case MirrorKind::kU32:
  case MirrorKind::kI32:
  case MirrorKind::kF32:
  case MirrorKind::kStruct:
    return std::nullopt;
  }
  return std::nullopt;
}

std::optional<f64> MirrorRecord::Number(const MirrorField &field,
                                        u32 index) const {
  const u32 address = Address();
  if (!address || index >= field.count)
    return std::nullopt;
  return MirrorCollection::NumberAt(
      address + field.offset + index * MirrorCollection::ElementSize(field),
      field.kind);
}

std::optional<std::string> MirrorRecord::Text(const MirrorField &field) const {
  const u32 address = Address();
  if (!address)
    return std::nullopt;
  return MirrorCollection::TextAt(address + field.offset, field);
}

bool MirrorRecord::Live() const {
  return collection_ && collection_->Holds(*this);
}

std::optional<std::string> MirrorCollection::WideText(u32 va, u32 cap) {
  rex::kernel::GuestMemory *memory = REX_GUEST_MEMORY();
  if (!memory)
    return std::nullopt;
  const auto text = memory->ReadString16(va, cap);
  if (!text)
    return std::nullopt;
  return rex::string::ToUTF8(*text);
}

bool MirrorCollection::SameText(std::string_view a, std::string_view b) {
  return rex::string::utf8_equal_case(a, b);
}

bool MirrorCollection::TextKeyed() const { return id_ && IsText(id_->kind); }

MirrorRange MirrorCollection::Rows() const {
  const MirrorRange rows = range_();
  if (!rows.first || rows.count > kRowCap)
    return {};
  if (rows.group && rows.stride < u64{rows.group} * type_->size)
    return {};
  const u64 end =
      rows.group ? u64{rows.first} +
                       (u64{rows.count} / rows.group + 1) * rows.stride
                 : u64{rows.first} + u64{rows.count} * type_->size;
  if (end > 0xFFFFFFFFull)
    return {};
  return rows;
}

u32 MirrorCollection::RowAddress(const MirrorRange &rows, u32 index) const {
  if (!rows.group)
    return rows.first + index * type_->size;
  return rows.first + index / rows.group * rows.stride +
         index % rows.group * type_->size;
}

std::optional<u32> MirrorCollection::RowIndex(const MirrorRange &rows,
                                              u32 address) const {
  if (address < rows.first)
    return std::nullopt;
  u32 offset = address - rows.first;
  u32 run = 0;
  if (rows.group) {
    run = offset / rows.stride * rows.group;
    offset %= rows.stride;
    if (offset >= rows.group * type_->size)
      return std::nullopt;
  }
  if (offset % type_->size != 0)
    return std::nullopt;
  const u32 index = run + offset / type_->size;
  if (index >= rows.count)
    return std::nullopt;
  return index;
}

MirrorRecord MirrorCollection::RecordAt(const MirrorRange &rows,
                                        size_t index) const {
  if (index >= rows.count)
    return {};
  const u32 slot = static_cast<u32>(index);
  const u32 address = RowAddress(rows, slot);
  if (!id_)
    return MirrorRecord(this, address, i64{idBase_} + slot + 1, std::string());
  if (TextKeyed()) {
    std::optional<std::string> key = TextAt(address + id_->offset, *id_);
    if (!key)
      return {};
    return MirrorRecord(this, address, 0, std::move(*key));
  }
  const std::optional<f64> number = NumberAt(address + id_->offset, id_->kind);
  if (!number)
    return {};
  return MirrorRecord(this, address, i64{idBase_} + static_cast<i64>(*number),
                      std::string());
}

MirrorRecord MirrorCollection::ListedAt(const MirrorRange &rows,
                                        size_t index) const {
  MirrorRecord record = RecordAt(rows, index);
  return record.HasId() ? record : MirrorRecord();
}

bool MirrorCollection::IdBelowZero(const MirrorRange &rows, u32 index) const {
  if (!id_ || TextKeyed())
    return false;
  const std::optional<f64> number =
      NumberAt(RowAddress(rows, index) + id_->offset, id_->kind);
  return number && i64{idBase_} + static_cast<i64>(*number) < 0;
}

size_t MirrorCollection::Size() const {
  const MirrorRange rows = Rows();
  size_t count = 0;
  for (u32 i = 0; i < rows.count; ++i)
    if (!IdBelowZero(rows, i))
      ++count;
  return count;
}

MirrorRecord MirrorCollection::At(size_t index) const {
  return ListedAt(Rows(), index);
}

MirrorRecord MirrorCollection::Get(u32 id) const {
  const i64 number = i64{id} - idBase_;
  if (TextKeyed() || number < 0)
    return {};
  const MirrorRange rows = Rows();
  if (!id_)
    return number ? RecordAt(rows, static_cast<size_t>(number - 1))
                  : MirrorRecord();
  for (u32 i = 0; i < rows.count; ++i) {
    const std::optional<f64> stored =
        NumberAt(RowAddress(rows, i) + id_->offset, id_->kind);
    if (stored && *stored == static_cast<f64>(number))
      return RecordAt(rows, i);
  }
  return {};
}

MirrorRecord MirrorCollection::Get(std::string_view key) const {
  if (!TextKeyed())
    return {};
  const MirrorRange rows = Rows();
  for (u32 i = 0; i < rows.count; ++i) {
    const std::optional<std::string> stored =
        TextAt(RowAddress(rows, i) + id_->offset, *id_);
    if (stored && *stored == key)
      return RecordAt(rows, i);
  }
  return {};
}

MirrorRecord MirrorCollection::Find(std::string_view name) const {
  const MirrorRange rows = Rows();
  if (computed_.text && computed_.finds) {
    for (u32 i = 0; i < rows.count; ++i) {
      MirrorRecord record = ListedAt(rows, i);
      if (!record.Collection())
        continue;
      const std::optional<std::string> text = computed_.text(record);
      if (text && SameText(*text, name))
        return record;
    }
  }
  if (!name_ || !IsText(name_->kind))
    return {};
  for (u32 i = 0; i < rows.count; ++i) {
    const std::optional<std::string> stored =
        TextAt(RowAddress(rows, i) + name_->offset, *name_);
    if (stored && SameText(*stored, name) && !IdBelowZero(rows, i))
      return RecordAt(rows, i);
  }
  return {};
}

bool MirrorCollection::Matches(const MirrorRange &rows, u32 index,
                               std::span<const MirrorMatch> matches) const {
  const u32 address = RowAddress(rows, index);
  for (const MirrorMatch &match : matches) {
    if (match.computed && match.computed->number) {
      const MirrorRecord record = RecordAt(rows, index);
      const std::optional<u32> number =
          record.Collection() ? match.computed->number(record) : std::nullopt;
      if (!number || static_cast<f64>(*number) != match.number)
        return false;
      continue;
    }
    if (match.computed) {
      const MirrorRecord record = RecordAt(rows, index);
      const std::optional<std::string> text =
          record.Collection() ? match.computed->text(record) : std::nullopt;
      if (!text || *text != match.text)
        return false;
      continue;
    }
    const MirrorField *field = match.field ? match.field : id_;
    if (!field) {
      if (static_cast<f64>(i64{idBase_} + index + 1) != match.number)
        return false;
      continue;
    }
    if (!IsScalar(*field))
      return false;
    const u32 va = address + field->offset;
    if (IsText(field->kind)) {
      const std::optional<std::string> stored = TextAt(va, *field);
      if (!stored || *stored != match.text)
        return false;
      continue;
    }
    const std::optional<f64> stored = NumberAt(va, field->kind);
    if (!stored)
      return false;
    if (field->kind == MirrorKind::kF32) {
      if (static_cast<f32>(*stored) != static_cast<f32>(match.number))
        return false;
      continue;
    }
    const f64 base = match.field ? 0.0 : static_cast<f64>(idBase_);
    if (*stored + base != match.number)
      return false;
  }
  return true;
}

std::vector<MirrorRecord>
MirrorCollection::Where(std::span<const MirrorMatch> matches) const {
  std::vector<MirrorRecord> out;
  const MirrorRange rows = Rows();
  for (u32 i = 0; i < rows.count; ++i) {
    if (!Matches(rows, i, matches))
      continue;
    if (MirrorRecord record = ListedAt(rows, i))
      out.push_back(std::move(record));
  }
  return out;
}

MirrorRecord
MirrorCollection::First(std::span<const MirrorMatch> matches) const {
  const MirrorRange rows = Rows();
  for (u32 i = 0; i < rows.count; ++i) {
    if (!Matches(rows, i, matches))
      continue;
    if (MirrorRecord record = ListedAt(rows, i))
      return record;
  }
  return {};
}

std::vector<MirrorRecord> MirrorCollection::All() const {
  return Where({});
}

std::vector<MirrorRecord> MirrorCollection::RowsWithNoId() const {
  std::vector<MirrorRecord> out;
  const MirrorRange rows = Rows();
  for (u32 i = 0; i < rows.count; ++i) {
    if (!IdBelowZero(rows, i))
      continue;
    if (MirrorRecord record = RecordAt(rows, i))
      out.push_back(std::move(record));
  }
  return out;
}

bool MirrorCollection::Holds(const MirrorRecord &record) const {
  if (record.collection_ != this)
    return false;
  const MirrorRange rows = Rows();
  const u32 address = record.address_;
  const std::optional<u32> slot = RowIndex(rows, address);
  if (!slot)
    return false;
  if (!id_)
    return record.id_ == i64{idBase_} + *slot + 1;
  if (TextKeyed()) {
    const std::optional<std::string> key =
        TextAt(address + id_->offset, *id_);
    return key && *key == record.key_;
  }
  const std::optional<f64> number = NumberAt(address + id_->offset, id_->kind);
  return number && i64{idBase_} + static_cast<i64>(*number) == record.id_;
}

std::optional<u32> MirrorCollection::IdOf(const MirrorRecord &record) const {
  if (record.collection_ != this || !record.HasId())
    return std::nullopt;
  return record.Id();
}

std::string_view MirrorCollection::NameField() const {
  if (computed_.text)
    return computed_.lua;
  return name_ ? name_->lua : std::string_view();
}

MirrorRow MirrorCollection::Describe(const MirrorRecord &record, u32 address,
                                     MirrorLabeler label) const {
  MirrorRow row;
  row.id = record.Id();
  row.key = record.Key();
  if (computed_.text) {
    if (std::optional<std::string> text = computed_.text(record)) {
      row.name = *text;
      row.fields.push_back({std::string(computed_.lua), std::move(*text), {}});
    } else {
      row.fields.push_back({std::string(computed_.lua), kNoValue, {}});
    }
  } else if (computed_.number) {
    const std::optional<u32> number = computed_.number(record);
    std::string value = number ? std::to_string(*number) : kNoValue;
    if (number && computed_.set)
      if (const std::string word = computed_.set->Label(*number);
          !word.empty())
        value = std::format("{} ({})", word, value);
    row.fields.push_back({std::string(computed_.lua), std::move(value), {}});
  }
  for (const MirrorField &field : type_->fields) {
    if (&field == name_ && row.name.empty()) {
      if (std::optional<std::string> text =
              TextAt(address + field.offset, field))
        row.name = std::move(*text);
    }
    row.fields.push_back(FieldEntry(address, address, field, *this, label));
  }
  return row;
}

std::vector<MirrorRow> MirrorCollection::Snapshot(MirrorLabeler label) const {
  std::vector<MirrorRow> out;
  const MirrorRange rows = Rows();
  out.reserve(rows.count);
  for (u32 i = 0; i < rows.count; ++i) {
    const MirrorRecord record = ListedAt(rows, i);
    if (!record.Collection())
      continue;
    out.push_back(Describe(record, RowAddress(rows, i), label));
  }
  return out;
}

std::optional<u32>
MirrorCollection::IndexOf(const MirrorRecord &record) const {
  if (!Holds(record))
    return std::nullopt;
  return RowIndex(Rows(), record.address_);
}

} // namespace bd::engine
