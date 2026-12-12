/**
 * @file    engine/script/stage_record.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/script/stage_record.h"

#include <cstdio>
#include <string>
#include <unordered_set>
#include <vector>

#include <rex/string/text.h>

#include "core/memory_helpers.h"
#include "core/parse.h"

namespace bd::engine {

namespace addr {
// The namelist_map_<locale>.u16 table bdMapDataInit fills, one vector per
// category. bdStageRecordFindByNumber (0x82394220) is the engine's own lookup.
inline constexpr u32 kStageRecordVectors = 0x82DEB908;
} // namespace addr

namespace {

constexpr u32 kMaxCategory = 8; // bdStageRecordFindByNumber's own bound

constexpr u32 kAreaDivisor = 100;
constexpr u32 kIndoorAreaScale = 10000;
constexpr size_t kStemLength = 7;
constexpr size_t kPrefixLength = 2;

using StageVector = rex::kernel::GuestStdVector<
    StageRecord_t, rex::kernel::GuestStdVectorLayout::kWithAllocator>;
REX_STATIC_ASSERT_SIZE(StageVector, 0x10);

const StageVector *StageVectorAt(u32 cat) {
  if (cat > kMaxCategory)
    return nullptr;
  const auto *vec = mem::try_at<const StageVector>(
      addr::kStageRecordVectors + cat * sizeof(StageVector));
  return vec && vec->first.GetAddress() ? vec : nullptr;
}

u32 TwoDigits(const std::string &s, size_t at) {
  return static_cast<u32>((s[at] - '0') * 10 + (s[at + 1] - '0'));
}

} // namespace

StageRecord StageRecord::Find(u32 category, u32 combinedNum) {
  const StageVector *vec = StageVectorAt(category);
  if (!vec)
    return StageRecord();

  for (size_t i = 0; i < vec->size(); ++i) {
    const auto *rec = vec->TryAt(i);
    if (!rec || static_cast<u32>(rec->combinedNum) != combinedNum)
      continue;
    return StageRecord(vec->GetAddress(i));
  }
  return StageRecord();
}

std::string StageRecord::DisplayName() const {
  const auto *rec = Self<StageRecord_t>();
  if (!rec)
    return {};
  std::u16string name;
  for (const be_u16 &unit : rec->name) {
    if (!unit)
      break;
    name.push_back(static_cast<char16_t>(static_cast<u16>(unit)));
  }
  return rex::string::ToUTF8(name);
}

StemResult StageRecord::ParseName(std::string_view stem,
                                  AreaCategory &category, u32 &combinedNum) {
  const std::string s = rex::string::utf8_lower_ascii(stem);

  if (s.size() < kPrefixLength)
    return StemResult::Malformed;
  const std::string prefix = s.substr(0, kPrefixLength);
  if (prefix == "wc" || prefix == "wd" || prefix == "eb" || prefix == "bt")
    return StemResult::Unsupported;
  if (s.size() != kStemLength)
    return StemResult::Malformed;

  if (prefix == "bg" || prefix == "dg") {
    if (!IsDigit(s[2]) || !IsDigit(s[3]) || s[4] != '_' || !IsDigit(s[5]) ||
        !IsDigit(s[6]))
      return StemResult::Malformed;
    category = prefix == "bg" ? AreaCategory::Bg : AreaCategory::Dg;
    combinedNum = TwoDigits(s, 2) * kAreaDivisor + TwoDigits(s, 5);
    return StemResult::Ok;
  }

  if (prefix == "bi") {
    if (!IsDigit(s[2]) || !IsDigit(s[3]) || s[4] < 'a' || s[4] > 'z' ||
        !IsDigit(s[5]) || !IsDigit(s[6]))
      return StemResult::Malformed;
    category = AreaCategory::Bi;
    combinedNum = TwoDigits(s, 2) * kIndoorAreaScale +
                  static_cast<u32>(s[4] - 'a') * kAreaDivisor +
                  TwoDigits(s, 5);
    return StemResult::Ok;
  }

  return StemResult::Malformed;
}

void StageRecord::BuildName(char *out, size_t cap, u32 cat, u32 num) {
  if (cap == 0)
    return;
  out[0] = '\0';
  const u32 hi = num / 100u;
  const u32 lo = num % 100u;
  const auto area = static_cast<AreaCategory>(cat);
  switch (area) {
  case AreaCategory::Gr:
    std::snprintf(out, cap, "gr%02u_%02u", hi, lo);
    break;
  case AreaCategory::Bg:
    std::snprintf(out, cap, "bg%02u_%02u", hi, lo);
    break;
  case AreaCategory::Dg:
    std::snprintf(out, cap, "dg%02u_%02u", hi, lo);
    break;
  case AreaCategory::Wc:
    std::snprintf(out, cap, "wc%02u_%02u", hi, lo);
    break;
  case AreaCategory::Eb:
    std::snprintf(out, cap, "eb%02u_%02u", hi, lo);
    break;
  case AreaCategory::Sp:
    std::snprintf(out, cap, "sp%02u_%02u", hi, lo);
    break;
  case AreaCategory::Bt:
    std::snprintf(out, cap, "bt%02u_%02u", hi, lo);
    break;
  case AreaCategory::Bi:
    // The 'a' at out[4] is stepped by (num % 10000) / 100.
    std::snprintf(out, cap, "bi%02ua%02u", num / 10000u, lo);
    if (cap > 4 && out[4])
      out[4] = static_cast<char>(out[4] + (num % 10000u) / 100u);
    break;
  case AreaCategory::Wd:
    // The 'a' at out[3] is stepped by hi, skipping 'l'.
    std::snprintf(out, cap, "wd_a%02u", lo + 1u);
    if (cap > 3 && out[3]) {
      unsigned c = static_cast<unsigned char>(out[3]) + hi;
      if (c >= 'l')
        ++c;
      out[3] = static_cast<char>(c);
    }
    break;
  default:
    break;
  }
}

std::string StageRecord::Name(u32 category, u32 combinedNum) {
  char buf[kStageStemCap];
  BuildName(buf, sizeof(buf), category, combinedNum);
  return buf;
}

std::vector<std::string> StageRecord::Names(AreaCategory category) {
  std::vector<std::string> out;
  const u32 cat = static_cast<u32>(category);
  const StageVector *vec = StageVectorAt(cat);
  if (!vec)
    return out;
  std::unordered_set<std::string> seen;
  for (size_t i = 0; i < vec->size(); ++i) {
    const auto *rec = vec->TryAt(i);
    if (!rec)
      continue;
    std::string name = Name(cat, static_cast<u32>(rec->combinedNum));
    if (!name.empty() && seen.insert(name).second)
      out.push_back(std::move(name));
  }
  return out;
}

} // namespace bd::engine
