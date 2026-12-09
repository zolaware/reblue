/**
 * @file    engine/mirror.h
 * @brief   The engine mirror: field lists over the engine's own row structs,
 *          record handles, and the collections db serves.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/types.h>

#include "engine/object.h"

namespace bd::engine {

enum class MirrorKind : u8 {
  kU16,
  kI16,
  kU32,
  kI32,
  kF32,
  kText8,
  kText16,
  kTextPtr8,
  kTextPtr16,
  kStruct,
  kLabel,
};

struct MirrorType;

// One member of an enum set.
struct EnumEntry {
  std::string_view name;
  u32 value = 0;
  const char *text = nullptr;

  template <typename E>
  static constexpr EnumEntry Of(std::string_view name, E value) {
    return {name, static_cast<u32>(value)};
  }
};

// One enum set. With bits the members are flag bits, and a word reads as every
// member whose bit it holds.
struct EnumSet {
  std::string_view name;
  std::span<const EnumEntry> entries;
  bool bits = false;
  const char *source = nullptr;

  std::string Prefix() const;
  std::string Constant(std::string_view member) const;

  // Null for a name the set does not hold.
  const EnumEntry *Named(std::string_view member) const;
  // The first member that has the value, null for none.
  const EnumEntry *Holding(u32 value) const;
  // The member name a word reads as, empty for a word with none.
  std::string Label(u32 value) const;
};

class MirrorCollection;

// What a field of a definition or an argument of a call holds. A kMember is
// one member of set, or one of numbers, or with wholeAllowed any whole number
// from low to high. A kMembers is a list of members of set, or with
// wholeAllowed one whole number from low to high. A kRow is a row of rows or
// its id from low to high. A kAny is read by the call itself.
enum class FieldType : u8 {
  kText,
  kWhole,
  kMember,
  kMembers,
  kList,
  kBlock,
  kNumber,
  kRow,
  kFunction,
  kAny,
};

// One field of a definition such as db.skill:Add, or one argument of
// a call. fallback is the value the README names as the default, as it is
// written in a script, empty for a field with none. A field with withType
// goes with that member of EFFECT_TYPE_ and with no other. A
// lenient argument that is absent or of another type reads as absent, and
// the call answers nil or false instead of raising.
//
// The messages take the call text, such as db.skill:Add, and all read
// "'<name>' of <call> is <what>".
struct LuaField {
  std::string_view name;
  FieldType type = FieldType::kWhole;
  const EnumSet *set = nullptr;
  std::span<const u32> numbers;
  i64 low = 0;
  i64 high = 0;
  bool wholeAllowed = false;
  bool required = false;
  // Documentation only. Printed in the Required column in place of Yes, for a
  // field a new row needs and an update does not. Does not change parsing.
  const char *requiredText = nullptr;
  bool atLeastOne = false;
  std::string_view fallback;
  std::string_view withType;
  const MirrorCollection *rows = nullptr;
  bool lenient = false;
  // A kBlock's own fields, or a kList's one element field.
  std::span<const LuaField> (*fields)() = nullptr;
  const char *text = nullptr;
  // The LuaStruct a table argument, or each element of a list, is read as.
  std::string_view table;
  const char *typeText = nullptr;
  const char *luaType = nullptr;

  static std::string Is(std::string_view call, std::string_view name,
                        std::string_view what);
  static std::string NotAFieldMessage(std::string_view call,
                                      std::string_view name);
  static std::string KeysMessage(std::string_view call);

  // What the field holds, as the messages word it.
  std::string What() const;
  std::string Message(std::string_view call) const;
  std::string RangeMessage(std::string_view call) const;
  std::string SetMessage(std::string_view call) const;
  std::string NeedsMemberMessage(std::string_view call) const;

  // The message for a value the field does not take, empty for one it does.
  std::optional<std::string> CheckWhole(std::string_view call,
                                        i64 value) const;
  std::optional<std::string> CheckMember(std::string_view call,
                                         i64 value) const;
  std::optional<std::string> CheckMembers(std::string_view call,
                                          u32 mask) const;
};

// A table a script passes or receives, listed once with its fields. name is
// the page name. A field, argument, return or hook argument that holds the
// table names it in its table.
struct LuaStruct {
  std::string_view name;
  const char *text = nullptr;
  std::span<const LuaField> fields;
};

// One line per field of a row struct. count is the element count of an array,
// cap the most characters a text read takes, element the type of a kStruct.
// label gives the text a kLabel field reads as for the stored word, empty for
// a word it has no text for. elementNames, when set, holds count words that
// name the slots of an array, an empty one leaving its slot numbered. set
// names the enum set a numeric field holds a member of.
struct MirrorField {
  std::string_view lua;
  u32 offset = 0;
  MirrorKind kind = MirrorKind::kU32;
  u32 count = 1;
  u32 cap = 0;
  const MirrorType *element = nullptr;
  std::string (*label)(u32) = nullptr;
  const std::string_view *elementNames = nullptr;
  const EnumSet *set = nullptr;
};

struct MirrorType {
  std::string_view lua;
  u32 size = 0;
  std::span<const MirrorField> fields;

  constexpr const MirrorField *Field(std::string_view name) const {
    for (const MirrorField &field : fields)
      if (field.lua == name)
        return &field;
    return nullptr;
  }
};

// Where a collection's rows are right now. Empty while the table is not
// loaded. With group set the rows sit in runs of that many, one run every
// stride bytes.
struct MirrorRange {
  u32 first = 0;
  u32 count = 0;
  u32 group = 0;
  u32 stride = 0;
};

class MirrorRecord;
class MirrorCollection;

// One field of a row as plain text. An array or a struct has no value of its
// own and holds its elements in items.
struct MirrorEntry {
  std::string name;
  std::string value;
  std::vector<MirrorEntry> items;
};

// A copy of one row that holds no engine address, so another thread can read
// it. name is the computed field's text when the collection has one and the
// name field's otherwise.
struct MirrorRow {
  u32 id = 0;
  std::string key;
  std::string name;
  bool added = false;
  bool changed = false;
  std::vector<MirrorEntry> fields;
};

// The member name a numeric field reads as, empty for a value or a field it
// has none for. row is the address of the row the field sits in.
using MirrorLabeler = std::string (*)(const MirrorCollection &,
                                      const MirrorField &, u32 value, u32 row);

// A read only field worked out from a row and not stored in it, text or with
// number a whole number that is a member of set. Empty for a row it has no
// value for. Find matches a text field ahead of the name field unless finds
// is clear.
struct MirrorComputed {
  using Text = std::optional<std::string> (*)(const MirrorRecord &);
  using Number = std::optional<u32> (*)(const MirrorRecord &);

  std::string_view lua;
  Text text = nullptr;
  bool finds = true;
  Number number = nullptr;
  const EnumSet *set = nullptr;
};

// One equality test of a Where. A text field and a computed text field
// compare text, any other number. With neither set it tests the key Get takes.
struct MirrorMatch {
  const MirrorField *field = nullptr;
  const MirrorComputed *computed = nullptr;
  f64 number = 0;
  std::string text;
};

class MirrorCollection;

// A row of a collection. It reads as empty once its address is outside the
// collection's current rows or the row there carries another key.
class MirrorRecord : public Object {
public:
  MirrorRecord() = default;

  const MirrorCollection *Collection() const { return collection_; }

  // The key Get takes: Id for a collection keyed by number, Key for one
  // keyed by text. Id is 0 for a row with no id.
  u32 Id() const { return id_ < 0 ? 0 : static_cast<u32>(id_); }
  bool HasId() const { return id_ >= 0; }
  const std::string &Key() const { return key_; }

  // Empty for a record that is gone, a text field or an index past count.
  std::optional<f64> Number(const MirrorField &field, u32 index = 0) const;

  // Empty for a record that is gone, a field that is not text or a text
  // pointer that does not resolve.
  std::optional<std::string> Text(const MirrorField &field) const;

protected:
  bool Live() const override;

private:
  friend class MirrorCollection;

  MirrorRecord(const MirrorCollection *collection, u32 address, i64 id,
               std::string key)
      : Object(address), collection_(collection), id_(id),
        key_(std::move(key)) {}

  const MirrorCollection *collection_ = nullptr;
  i64 id_ = 0;
  std::string key_;
};

class MirrorCollection {
public:
  using Range = MirrorRange (*)();

  static constexpr u32 kRowCap = 8192;

  // Big endian UTF-16 as UTF-8, at most cap characters. Empty when the first
  // character is unreadable.
  static std::optional<std::string> WideText(u32 va, u32 cap);

  // Equal ignoring ASCII case.
  static bool SameText(std::string_view a, std::string_view b);

  static bool IsText(MirrorKind kind);
  static bool IsScalar(const MirrorField &field);
  static u32 ElementSize(const MirrorField &field);
  static std::optional<f64> NumberAt(u32 va, MirrorKind kind);
  static std::optional<std::string> TextAt(u32 va, const MirrorField &field);

  // idField is empty for a table whose id is the row index plus one.
  // idBase is added to the stored number to give the id the engine looks up.
  // A row whose id would be below zero has no id. Only RowsWithNoId lists it.
  constexpr MirrorCollection(std::string_view lua, const MirrorType &type,
                             Range range, std::string_view idField,
                             std::string_view nameField, i32 idBase = 0,
                             MirrorComputed computed = {})
      : lua_(lua), type_(&type), range_(range), id_(type.Field(idField)),
        name_(type.Field(nameField)), idBase_(idBase), computed_(computed) {}

  std::string_view Lua() const { return lua_; }
  const MirrorType &Type() const { return *type_; }
  bool TextKeyed() const;
  bool Named() const { return name_ != nullptr || computed_.text != nullptr; }

  // Null when the collection has no computed field of that name.
  constexpr const MirrorComputed *Computed(std::string_view name) const {
    return (computed_.text || computed_.number) && computed_.lua == name
               ? &computed_
               : nullptr;
  }
  constexpr const MirrorComputed *ComputedField() const {
    return Computed(computed_.lua);
  }

  size_t Size() const;
  MirrorRecord At(size_t index) const;
  MirrorRecord Get(u32 id) const;
  MirrorRecord Get(std::string_view key) const;

  // The first row whose computed field equals the text, ignoring ASCII case,
  // or else the first whose name field does.
  MirrorRecord Find(std::string_view name) const;

  std::vector<MirrorRecord> Where(std::span<const MirrorMatch> matches) const;
  MirrorRecord First(std::span<const MirrorMatch> matches) const;
  std::vector<MirrorRecord> All() const;

  std::vector<MirrorRecord> RowsWithNoId() const;

  bool Holds(const MirrorRecord &record) const;

  // The key Get takes for a record made from this collection, empty for a
  // record of another one or a row with no id.
  std::optional<u32> IdOf(const MirrorRecord &record) const;

  // Every row copied into plain text, in table order. Engine thread.
  std::vector<MirrorRow> Snapshot(MirrorLabeler label = nullptr) const;

  // The Lua name of the field a row is listed by: the computed field when
  // there is one, else the name field, else empty.
  std::string_view NameField() const;

  // The position of a row among the rows, counting from zero. Empty for a
  // record that is gone.
  std::optional<u32> IndexOf(const MirrorRecord &record) const;

private:
  MirrorRange Rows() const;
  u32 RowAddress(const MirrorRange &rows, u32 index) const;
  std::optional<u32> RowIndex(const MirrorRange &rows, u32 address) const;
  MirrorRecord RecordAt(const MirrorRange &rows, size_t index) const;
  MirrorRecord ListedAt(const MirrorRange &rows, size_t index) const;
  bool IdBelowZero(const MirrorRange &rows, u32 index) const;
  bool Matches(const MirrorRange &rows, u32 index,
               std::span<const MirrorMatch> matches) const;
  MirrorRow Describe(const MirrorRecord &record, u32 address,
                     MirrorLabeler label) const;

  std::string_view lua_;
  const MirrorType *type_;
  Range range_;
  const MirrorField *id_;
  const MirrorField *name_;
  i32 idBase_;
  MirrorComputed computed_;
};

} // namespace bd::engine
