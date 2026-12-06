/**
 * @file    engine/react_gim.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/react_gim.h"

#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

#include <rex/ppc/hook.h>
#include <rex/string/text.h>

#include "core/i18n.h"
#include "engine/chara.h"
#include "engine/field_player_entity.h"
#include "engine/game.h"
#include "engine/ply_task.h"

REX_IMPORT(__imp__Gmk__FitItemSelectColumns, FitItemSelectColumns, void(u32));

namespace bd::engine {

namespace {

struct ReactGim_t {
  /* 0x000 */ u8 base[0x788]; // Gmk::Base
  /* 0x788 */ u8 unk_0x788[0x9C];
  /* 0x824 */ u8 point[SearchPoint::kStride];
  /* 0x938 */ u8 unk_0x938[0x04];
  /* 0x93C */ be_u32 selectState;
  /* 0x940 */ be_i32 selectTimer;
  /* 0x944 */ be_i32 selectedMember; // a slot id, or -1 for the whole party
  /* 0x948 */ be_u32 memberSelect;   // CommandSelectTask*
  /* 0x94C */ be_u32 statusPanel;    // SimpleStatusTask*
};
static_assert(offsetof(ReactGim_t, point) == 0x824);
static_assert(offsetof(ReactGim_t, selectState) == 0x93C);
static_assert(offsetof(ReactGim_t, selectTimer) == 0x940);
static_assert(offsetof(ReactGim_t, selectedMember) == 0x944);
static_assert(offsetof(ReactGim_t, memberSelect) == 0x948);
static_assert(offsetof(ReactGim_t, statusPanel) == 0x94C);
static_assert(sizeof(ReactGim_t) == 0x950);

// The value the status screen shows and the search point total behind it.
struct BoostedStat {
  const char *tag;
  u32 value;
  u32 boosts;
};

std::optional<BoostedStat> BoostedStatOf(const Player &member,
                                         SearchPointParam param) {
  const CharaStats stats = member.Stats();
  switch (param) {
  case SearchPointParam::Attack:
    return BoostedStat{"ATK", stats.attack,
                       member.PermanentBonus(PermanentBonus::kAttack)};
  case SearchPointParam::Defense:
    return BoostedStat{"DEF", stats.defense,
                       member.PermanentBonus(PermanentBonus::kDefense)};
  case SearchPointParam::MagicAttack:
    return BoostedStat{"MATK", stats.magicAttack,
                       member.PermanentBonus(PermanentBonus::kMagicAttack)};
  case SearchPointParam::MagicDefense:
    return BoostedStat{"MDEF", stats.magicDefense,
                       member.PermanentBonus(PermanentBonus::kMagicDefense)};
  case SearchPointParam::Agility:
    return BoostedStat{"AGI", stats.agility,
                       member.PermanentBonus(PermanentBonus::kAgility)};
  case SearchPointParam::MaxHP:
    return BoostedStat{"Max HP", member.MaxHP(),
                       member.PermanentBonus(PermanentBonus::kMaxHP)};
  case SearchPointParam::MaxMP:
    return BoostedStat{"Max MP", member.MaxMP(),
                       member.PermanentBonus(PermanentBonus::kMaxMP)};
  default:
    return std::nullopt;
  }
}

// Gmk__UpdateItemSelectState's own lookup for an option id.
Player PartyMember(u32 slotId) {
  for (const PlyTask &node : Game::Get().FieldPlayerEntity().Party()) {
    const Player member = node.Chara();
    if (member.Kind() == kCharaKindPlayer && member.SlotId() == slotId)
      return member;
  }
  return Player();
}

// The status screen's next figure at the cap.
constexpr std::string_view kCapFigure = "-";

// "1200/1550 (350)", the total held, the total the next level or rank needs
// and what is left. "-" at the cap.
std::u16string ProgressFigure(u32 current, std::optional<u32> goal) {
  if (!goal || *goal <= current)
    return rex::string::ToUTF16(kCapFigure);
  char text[CommandSelectTask::kSubTextChars];
  std::snprintf(text, sizeof(text), "%u/%u (%u)", current, *goal,
                *goal - current);
  return rex::string::ToUTF16(text);
}

// "Lvl:23"
std::u16string LevelTag(u32 level) {
  return rex::string::ToUTF16(i18n::Text("search_point.level") + ':' +
                              std::to_string(level));
}

// "ATK 54 (+6)" and "ATK 54" before any boost. Nothing for the other kinds.
std::optional<std::u16string> StatLabel(const Player &member,
                                        SearchPointParam param) {
  const auto stat = BoostedStatOf(member, param);
  if (!stat)
    return std::nullopt;
  char text[CommandSelectTask::kSubTextChars];
  const i32 boosts = static_cast<i32>(stat->boosts);
  if (boosts > 0)
    std::snprintf(text, sizeof(text), "%s %u (+%d)", stat->tag, stat->value,
                  boosts);
  else
    std::snprintf(text, sizeof(text), "%s %u", stat->tag, stat->value);
  return std::u16string(text, text + std::char_traits<char>::length(text));
}

// "Shu (Lvl:23)" and "1200/1550 (350)"
void LabelEXPEntry(CommandSelectTask &picker, int index, const Player &member) {
  picker.SetEntryText(index, picker.EntryText(index) + u" (" +
                                 LevelTag(member.Level()) + u")");
  picker.SetEntrySubText(index,
                         ProgressFigure(member.Exp(), member.NextLevelExp()));
}

// "Shu (Generalist Lvl:5)" and "45/54 (9)". Outside Japanese the engine puts
// the class the SP goes to in the second column, which moves after the name
// to make room. The class is the one PlyManTask_AddEXPAndSP credits.
void LabelSPEntry(CommandSelectTask &picker, int index, const Player &member) {
  const std::optional<CharaClass> active = member.ActiveClass();
  if (!active)
    return;
  const std::u16string className = picker.EntrySubText(index);
  std::u16string name = picker.EntryText(index) + u" (";
  if (!className.empty())
    name += className + u" ";
  picker.SetEntryText(index,
                      name + LevelTag(member.ClassRank(*active)) + u")");
  picker.SetEntrySubText(
      index, ProgressFigure(member.ClassSP(*active), member.NextRankSP(*active)));
}

void LabelMemberSelect(const ReactGim &gimmick) {
  const SearchPoint point = gimmick.Point();
  if (point.ParamTarget() != SearchPointTarget::One)
    return;
  CommandSelectTask picker = gimmick.MemberSelect();
  if (!picker)
    return;
  const SearchPointParam param = point.Param();
  const int count = picker.EntryCount();
  for (int i = 0; i < count; ++i) {
    const Player member = PartyMember(picker.EntryId(i));
    if (!member)
      continue;
    if (param == SearchPointParam::SP)
      LabelSPEntry(picker, i, member);
    else if (param == SearchPointParam::EXP)
      LabelEXPEntry(picker, i, member);
    else if (const auto label = StatLabel(member, param))
      picker.SetEntrySubText(i, *label);
  }
  FitItemSelectColumns(picker.Address());
}

} // namespace

SearchPoint ReactGim::Point() const {
  return Address() ? SearchPoint(Address() + offsetof(ReactGim_t, point))
                   : SearchPoint();
}

ItemSelectState ReactGim::SelectState() const {
  const auto *self = Self<ReactGim_t>();
  return static_cast<ItemSelectState>(
      self ? static_cast<u32>(self->selectState) : 0);
}

CommandSelectTask ReactGim::MemberSelect() const {
  const auto *self = Self<ReactGim_t>();
  return CommandSelectTask(self ? static_cast<u32>(self->memberSelect) : 0);
}

} // namespace bd::engine

// State Build creates the picker, adds one option per party member and fits
// the window, all in one call, and no later state touches the option text.
REX_DETOUR(Gmk__UpdateItemSelectState, u32,
           (u32 gimmick, u32 arg1, u64 arg2)) {
  using bd::engine::ItemSelectState;
  const bd::engine::ReactGim gim(gimmick);
  const ItemSelectState before = gim.SelectState();
  const u32 done = original(gimmick, arg1, arg2);
  if (before == ItemSelectState::Build &&
      gim.SelectState() == ItemSelectState::Open)
    bd::engine::LabelMemberSelect(gim);
  return done;
}
