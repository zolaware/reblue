/**
 * @file    engine/glyph_set.cpp
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include "engine/glyph_set.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/hid/input_system.h>
#include <rex/input_keys.h>
#include <rex/kernel/memory_view.h>
#include <rex/logging/log_category.h>
#include <rex/math.h>
#include <rex/module.h>
#include <rex/platform/process.h>
#include <rex/ppc/hook.h>
#include <rex/string/text.h>
#include <rex/types.h>

#include "core/cvar_table.h"
#include "core/guest_global.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "embedded.h"
#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/anime_input.h"
#include "engine/d2anime/anime_mount.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/anime_var.h"
#include "engine/d2anime/d2anime_task.h"
#include "engine/gfx/guest_texture.h"
#include "engine/input/actions.h"
#include "engine/input/binding_registry.h"
#include "engine/input/input_sources.h"
#include "engine/prompt_textures.h"
#include "engine/settings.h"
#include "engine/virtual_buttons.h"
#include "gpu/gpu.h"
#include "platform/platform.h"
#include "reblue_init.h"

REX_IMPORT(__imp__AnimeVarBag_FindVar, GlyphFindVar, u32(u32, u32));
// 0x8215D008, the element analogue of AnimeVar_ApplyFloatKeyframes: it pushes
// all five of an element's floats through the same per-value apply the engine
// runs after writing them. CampRank_ApplySlotUVs writes a UV rect and then
// calls this, so a write without it is a write the readers may never see.
// Named by the recompiler, and renaming it in functions.toml would cost a full
// rebuild for nothing.
REX_IMPORT(__imp__AnimeVar_nearby_D008, GlyphCommitVar, u32(u32));

namespace bd::engine {

namespace {

// The character UV cache, whose tail holds the one d2anime\Uv.csv bag that
// every 'uv.' name in the game resolves against.
REX_GUEST_GLOBAL(be_u32, kUiCharUvCache, 0x82DC98B4);

// bdUiCharUvCacheAcquire allocates it and loads d2anime\Uv.csv into uvAnime.
struct UiCharUvCache_t {
  /* 0x000 */ u8 unk_0x000[0x1B4];
  /* 0x1B4 */ be_u32 ready;
  /* 0x1B8 */ AnimeData_t uvAnime;
};
static_assert(offsetof(UiCharUvCache_t, ready) == 0x1B4);
static_assert(offsetof(UiCharUvCache_t, uvAnime) == 0x1B8);
REX_STATIC_ASSERT_SIZE(UiCharUvCache_t, 0x37C);

// Slots of AnimeVar_t::element that hold the UV rect.
constexpr int kElemU0 = 0;
constexpr int kElemV0 = 1;
constexpr int kElemU1 = 2;
constexpr int kElemV1 = 3;

constexpr int kSheetCols = int(GlyphSheet::kCols);
constexpr int kSheetRows = int(GlyphSheet::kRows);

// Key caps start at cell 32, in kBindableKeys order, then the arrow cluster
// and the three modifier caps close the run.
constexpr int kKeyCellBase = 32;
constexpr int kClusterCell = kKeyCellBase + int(platform::kBindableKeyCount);
constexpr int kModCellBase = kClusterCell + 1;
constexpr int kModCellCount = 3;

constexpr int kPadSetBase = kModCellBase + kModCellCount;
constexpr int kPadStickPressCell = Glyphs::kHelpCells;
constexpr int kPadDpadCell = kPadStickPressCell + 2;
constexpr int kPadStickDirCell = kPadDpadCell + 4;
constexpr int kPadSetCells = kPadStickDirCell + 8;
static_assert(kPadSetBase + (kPadSetLast + 1) * kPadSetCells <=
              kSheetCols * kSheetRows);

// A prompt pointed at this cell draws nothing. A button with no key bound to
// it shows this cell.
constexpr int kBlankCell = kSheetCols - 1;

constexpr Action kNoAction = Action::Count;
constexpr int kNoPadButton = -1;

struct GlyphCell {
  const char *name;
  int padCell;
  int padButton;
  Action action;

  // The cell whose art the prompt shows on a keyboard: the cap of the bound
  // key, the arrow cluster for the D-pad, or the blank cell for a button
  // nobody bound.
  int ArtCell() const {
    if (action == kNoAction)
      return kClusterCell;
    const int key = ChordCaps::Bound(action).key;
    return key < 0 ? kBlankCell : kKeyCellBase + key;
  }
};

constexpr GlyphCell kCells[] = {
    {"Help_A_Uv", 0, int(Button::A), Action::Confirm},
    {"Help_B_Uv", 1, int(Button::B), Action::Cancel},
    {"Help_X_Uv", 2, int(Button::X), Action::VoiceLanguage},
    {"Help_Y_Uv", 3, int(Button::Y), Action::MainMenu},
    {"Help_BACK_Uv", 8, int(Button::Back), Action::QuitMenu},
    {"Help_CROSS_Uv", 9, kNoPadButton, kNoAction},
    {"Help_LB_Uv", 16, int(Button::LB), Action::PrevPage},
    {"Help_RB_Uv", 17, int(Button::RB), Action::NextPage},
    {"Help_LT_Uv", 18, int(Button::LT), Action::FirstItem},
    {"Help_RT_Uv", 19, int(Button::RT), Action::LastItem},
    {"Help_STARTUv", 24, int(Button::Start), Action::WorldMap},
};
static_assert(int(rex::CountOf(kCells)) == Glyphs::kHelpCells);

// One name of the engine block FindVar reads. Longest name is Help_CROSS_Uv
// at thirteen characters.
struct CellName_t {
  char text[16];
};

constexpr const char *kSheetMount = "ui:glyph-sheet";
constexpr const char *kSheetKey = "d2anime\\res\\cmn_help_menue.dds";

constexpr double kCapShown = 255.0;
constexpr double kCapHidden = 0.0;
constexpr int kMinPairCapPx = 10;

struct ChordVarNames {
  std::string one, two, mod, key;
  std::string modX, modY, modW, modH;
  std::string keyX, keyY, keyW, keyH;

  static ChordVarNames Of(std::string_view posVar);
};

ChordVarNames ChordVarNames::Of(std::string_view posVar) {
  ChordVarNames n;
  n.one = std::format("{}One", posVar);
  n.two = std::format("{}Two", posVar);
  n.mod = std::format("{}Mod", posVar);
  n.key = std::format("{}Key", posVar);
  n.modX = n.mod + ".x";
  n.modY = n.mod + ".y";
  n.modW = n.mod + ".w";
  n.modH = n.mod + ".h";
  n.keyX = n.key + ".x";
  n.keyY = n.key + ".y";
  n.keyW = n.key + ".w";
  n.keyH = n.key + ".h";
  return n;
}

// Position of a pad button's art inside one pad set's block.
int PadSetIndex(int padButton) {
  constexpr int kPadLS = 6, kPadRS = 7, kPadLSUp = int(Button::LSUp);
  if (padButton >= int(Button::Up) && padButton <= int(Button::Right))
    return kPadDpadCell + padButton - int(Button::Up);
  if (padButton == kPadLS || padButton == kPadRS)
    return kPadStickPressCell + padButton - kPadLS;
  if (padButton >= kPadLSUp && padButton < kPadLSUp + 8)
    return kPadStickDirCell + padButton - kPadLSUp;
  for (int i = 0; i < Glyphs::kHelpCells; ++i) {
    if (kCells[i].padButton >= 0 && kCells[i].padButton == padButton)
      return i;
  }
  return -1;
}

int PadGlyphIndex(Action action) {
  for (const Source &s : Bindings::Get().Sources(action)) {
    if (s.type == SourceKind::kPadButton)
      return PadSetIndex(int(s.code));
  }
  return -1;
}

int PadSetCell(PadSet pad, int idx) {
  return kPadSetBase + static_cast<int>(pad) * kPadSetCells + idx;
}

// The embedded sheet with the shipped Xbox 360 help art copied into its Xbox
// 360 pad set, built on first use.
struct BaseSheet {
  std::vector<u8> bytes;
  CapBox xbox360Ink[Glyphs::kHelpCells]{};

  static const BaseSheet &Get();
};

const BaseSheet &BaseSheet::Get() {
  static const auto sheet = [] {
    constexpr auto embedded = bd::Embedded("glyphs/cmn_help_menue.dds");
    BaseSheet result;
    auto &blob = result.bytes;
    blob.assign(embedded.data, embedded.data + embedded.size);
    if (blob.size() <= GlyphSheet::kPayloadOffset)
      return result;

    constexpr u32 kStockCols = 4;
    constexpr u32 kCell = GlyphSheet::kCellPx;
    constexpr u32 kStockWidth = kStockCols * kCell;
    const auto stock = ReadShippedUiTexture(kSheetKey, kStockWidth, kStockWidth);
    if (stock.empty()) {
      REXBD_WARN("glyphs could not read the shipped Xbox 360 help sheet");
      return result;
    }

    GlyphSheet payload(blob.data() + GlyphSheet::kPayloadOffset,
                       blob.size() - GlyphSheet::kPayloadOffset);
    std::vector<u8> cell(size_t(kCell) * kCell * 4);
    for (int i = 0; i < Glyphs::kHelpCells; ++i) {
      const int x = kCells[i].padCell % kSheetCols;
      const int y = kCells[i].padCell / kSheetCols;
      for (u32 row = 0; row < kCell; ++row) {
        const size_t src =
            (size_t(y * kCell + row) * kStockWidth + x * kCell) * 4;
        std::memcpy(cell.data() + size_t(row) * kCell * 4, stock.data() + src,
                    kCell * 4);
      }
      const CapBox ink = GlyphSheet::CellInk(cell, kCell, 0);
      if (ink.w && ink.h) {
        payload.WriteCell(PadSetCell(PadSet::Xbox360, i), cell.data());
        result.xbox360Ink[i] = ink;
      }
    }
    return result;
  }();
  return sheet;
}

int PadArtCell(PadSet pad, int cellIndex) {
  const GlyphCell &c = kCells[cellIndex];
  const int idx = c.action == kNoAction ? cellIndex : PadGlyphIndex(c.action);
  return idx < 0 ? kBlankCell : PadSetCell(pad, idx);
}

// Where a cap inks inside its 64px cell, and the wider band the modifier cells
// get.
constexpr f32 kCellPx = f32(GlyphSheet::kCellPx);
constexpr f32 kInkX0 = f32(Glyphs::kKeyInkX0Px) / kCellPx;
constexpr f32 kInkX1 = f32(Glyphs::kKeyInkX1Px) / kCellPx;
constexpr f32 kInkY0 = f32(Glyphs::kInkY0Px) / kCellPx;
constexpr f32 kInkY1 = f32(Glyphs::kInkY1Px) / kCellPx;
constexpr f32 kModInkX0 = f32(Glyphs::kModInkX0Px) / kCellPx;
constexpr f32 kModInkX1 = f32(Glyphs::kModInkX1Px) / kCellPx;

// The pad family the player picked in RecompLauncher, which knows the pad
// better than the host's brand guess.
std::optional<PadSet> LauncherPadSet() {
  static const std::optional<PadSet> pad = []() -> std::optional<PadSet> {
    const auto value = rex::platform::GetEnvironmentValue("RECOMPLAUNCHER_PAD");
    if (value == "xbox")
      return PadSet::XboxSeries;
    if (value == "playstation")
      return PadSet::PlayStation;
    return std::nullopt;
  }();
  return pad;
}

// Read from the environment rather than written to a setting, so the Big
// Picture prompts last for this run and are never saved.
bool LauncherBigPicture() {
  static const bool on =
      rex::platform::GetEnvironmentValue("RECOMPLAUNCHER_MODE") == "bigpicture";
  return on;
}

// The connected pad's own art, for PadSet::Auto. A pad the host cannot place
// gets the Xbox 360 art.
PadSet HostPadSet() {
  if (const std::optional<PadSet> launcher = LauncherPadSet())
    return *launcher;
  switch (platform::ConnectedPad()) {
  case platform::PadBrand::XboxSeries:
    return PadSet::XboxSeries;
  case platform::PadBrand::PlayStation:
    return PadSet::PlayStation;
  case platform::PadBrand::Switch:
    return PadSet::Switch;
  case platform::PadBrand::SteamDeck:
    return PadSet::SteamDeck;
  default:
    return PadSet::Xbox360;
  }
}

} // namespace

int Glyphs::KeyIndex(const rex::InputSource &source) {
  if (source.type != SourceKind::kKey)
    return -1;
  const auto key = static_cast<rex::VirtualKey>(source.code);
  const auto *begin = std::begin(platform::kBindableKeys);
  const auto *end = std::end(platform::kBindableKeys);
  const auto *found = std::find(begin, end, key);
  return found == end ? -1 : static_cast<int>(found - begin);
}

ChordCaps ChordCaps::Bound(Action action) {
  constexpr rex::KeyModifiers kOrder[] = {rex::KeyModifiers::kShift,
                                          rex::KeyModifiers::kCtrl,
                                          rex::KeyModifiers::kAlt};
  ChordCaps out;
  for (const Source &s : Bindings::Get().Sources(action)) {
    if (s.type != SourceKind::kKey)
      continue;
    out.key = Glyphs::KeyIndex(s);
    for (const rex::KeyModifiers mod : kOrder) {
      if ((u8(s.modifiers) & u8(mod)) != 0)
        out.mods[out.modCount++] = Glyphs::ModifierIndex(mod);
    }
    return out;
  }
  return out;
}

const char *ToString(GlyphSet set) {
  switch (set) {
  case GlyphSet::Auto:
    return "auto";
  case GlyphSet::Controller:
    return "controller";
  case GlyphSet::Keyboard:
    return "keyboard";
  }
  return "?";
}

const char *ToString(PadSet set) {
  switch (set) {
  case PadSet::Auto:
    return "auto";
  case PadSet::Xbox360:
    return "xbox360";
  case PadSet::XboxSeries:
    return "xbox";
  case PadSet::PlayStation:
    return "playstation";
  case PadSet::Switch:
    return "switch";
  case PadSet::SteamDeck:
    return "steamdeck";
  }
  return "?";
}

Glyphs &Glyphs::Get() {
  static Glyphs s;
  return s;
}

void Glyphs::InitOnce() {
  if (started_)
    return;
  started_ = true;
  autoPad_ = HostPadSet();

  LayoutMount mount;
  mount.AddRaw(kSheetKey, [] { return Glyphs::Get().ComposeSheet(); });
  mount.Publish(kSheetMount);
  PromptTextures::Get().Publish();
  bindGeneration_ = Bindings::Get().Generation();
}

void Glyphs::Rebind() {
  bound_ = false;
  const u32 cache = mem::global_load(kUiCharUvCache);
  if (!cache)
    return;
  const u32 bag = cache + offsetof(UiCharUvCache_t, uvAnime);

  // One engine block for the eleven names, allocated once and reused across
  // every camp visit. FindVar takes an engine pointer, so the names have to live
  // where the engine can read them.
  if (!nameBlock_) {
    nameBlock_ =
        gpu::HostHeap::Get().AllocGuest(sizeof(CellName_t) * kHelpCells, 16);
    if (!nameBlock_) {
      REXBD_WARN("glyphs no engine memory for cell names, prompts stay stock");
      return;
    }
    for (int i = 0; i < kHelpCells; ++i) {
      auto *dst = mem::try_at<CellName_t>(
          nameBlock_ + u32(i) * u32(sizeof(CellName_t)));
      if (dst)
        rex::string::CopyTruncating(dst->text, kCells[i].name,
                                    sizeof(dst->text));
    }
  }

  for (int i = 0; i < kHelpCells; ++i) {
    const u32 va = GlyphFindVar(
        bag, nameBlock_ + u32(i) * u32(sizeof(CellName_t)));
    const auto *var = mem::try_at<const AnimeVar_t>(va);
    vars_[i] = (var && var->Is(AnimeVarType::Element)) ? va : 0;
  }
  bound_ = true;
  Apply();
}

void Glyphs::Reset() {
  nameBlock_ = 0;
  bound_ = false;
  for (u32 &va : vars_)
    va = 0;
}

void Glyphs::WriteCell(u32 va, int cell) const {
  const UVRect r = GlyphSheet::CellRect(cell);
  if (auto *var = mem::try_at<AnimeVar_t>(va)) {
    var->element[kElemU0] = r.u0;
    var->element[kElemV0] = r.v0;
    var->element[kElemU1] = r.u1;
    var->element[kElemV1] = r.v1;
  }
  GlyphCommitVar(va);
}

UVRect Glyphs::ActionUV(Action action) const {
  if (action == kNoAction) {
    for (const GlyphCell &c : kCells) {
      if (c.action == kNoAction)
        return GlyphSheet::CellRect(c.padCell);
    }
    return GlyphSheet::CellRect(kBlankCell);
  }
  if (resolved_ == GlyphSet::Keyboard) {
    const int key = ChordCaps::Bound(action).key;
    return GlyphSheet::CellRect(key < 0 ? kBlankCell : kKeyCellBase + key);
  }
  const int idx = PadGlyphIndex(action);
  return GlyphSheet::CellRect(idx < 0 ? kBlankCell
                                       : PadSetCell(pad_, idx));
}

bool Glyphs::ChordUV(Action action, UVRect &mod, UVRect &key) const {
  if (resolved_ != GlyphSet::Keyboard || action == kNoAction)
    return false;
  const ChordCaps chord = ChordCaps::Bound(action);
  if (chord.key < 0 || chord.modCount != 1)
    return false;
  mod = ModifierArtUV(chord.mods[0]);
  key = KeyArtUV(chord.key);
  return true;
}

UVRect Glyphs::KeyArtUV(int keyIndex) {
  const int cell = keyIndex < 0 ? kBlankCell : kKeyCellBase + keyIndex;
  const UVRect c = GlyphSheet::CellRect(cell);
  const f32 w = c.u1 - c.u0;
  const f32 h = c.v1 - c.v0;
  return {c.u0 + kInkX0 * w, c.v0 + kInkY0 * h, c.u0 + kInkX1 * w,
          c.v0 + kInkY1 * h};
}

std::vector<u8> Glyphs::SheetPixels() {
  return DecodeGuestUiTexture(BaseSheet::Get().bytes,
                              GlyphSheet::kCols * GlyphSheet::kCellPx,
                              GlyphSheet::kRows * GlyphSheet::kCellPx);
}

int Glyphs::PadSheetCell(int padButton) const {
  const int idx = PadSetIndex(padButton);
  return idx < 0 ? -1 : PadSetCell(pad_, idx);
}

bool Glyphs::PadButtonUV(int padButton, UVRect &uv) const {
  const int index = PadSetIndex(padButton);
  if (index < 0)
    return false;
  const UVRect c = GlyphSheet::CellRect(PadSetCell(pad_, index));
  const f32 w = c.u1 - c.u0;
  const f32 h = c.v1 - c.v0;
  if (pad_ == PadSet::Xbox360 && index < kHelpCells) {
    const CapBox &ink = BaseSheet::Get().xbox360Ink[index];
    if (ink.w && ink.h) {
      uv = {c.u0 + w * ink.x / kCellPx, c.v0 + h * ink.y / kCellPx,
            c.u0 + w * (ink.x + ink.w) / kCellPx,
            c.v0 + h * (ink.y + ink.h) / kCellPx};
      return true;
    }
  }
  uv = {c.u0 + kInkX0 * w, c.v0 + kInkY0 * h, c.u0 + kInkX1 * w,
        c.v0 + kInkY1 * h};
  return true;
}

int Glyphs::ModifierIndex(rex::KeyModifiers mods) {
  switch (mods) {
  case rex::KeyModifiers::kShift:
    return 0;
  case rex::KeyModifiers::kCtrl:
    return 1;
  case rex::KeyModifiers::kAlt:
    return 2;
  default:
    return -1;
  }
}

UVRect Glyphs::ModifierArtUV(int modIndex) {
  const int cell = (modIndex < 0 || modIndex >= kModCellCount)
                       ? kBlankCell
                       : kModCellBase + modIndex;
  const UVRect c = GlyphSheet::CellRect(cell);
  const f32 w = c.u1 - c.u0;
  const f32 h = c.v1 - c.v0;
  return {c.u0 + kModInkX0 * w, c.v0 + kInkY0 * h, c.u0 + kModInkX1 * w,
          c.v0 + kInkY1 * h};
}

void Glyphs::Apply() {
  ++generation_;
  if (!bound_)
    return;
  // Always the pad cell. The shipped rects assume the disc's 4x4 sheet, so
  // the bag has to be rewritten onto this sheet's grid, but the values never
  // move again: what a device change moves is the texels under them, which is
  // the only write that reaches CSVs the engine already parsed.
  for (int i = 0; i < kHelpCells; ++i) {
    if (vars_[i])
      WriteCell(vars_[i], kCells[i].padCell);
  }
}

std::vector<u8> Glyphs::ComposeSheet() const {
  const auto &sheet = BaseSheet::Get().bytes;
  auto blob = sheet;
  if (blob.size() <= GlyphSheet::kPayloadOffset)
    return blob;
  const bool keyboard = resolved_ == GlyphSet::Keyboard;
  GlyphSheet payload(blob.data() + GlyphSheet::kPayloadOffset,
                     blob.size() - GlyphSheet::kPayloadOffset);
  const u8 *src = sheet.data() + GlyphSheet::kPayloadOffset;
  for (int i = 0; i < kHelpCells; ++i) {
    const GlyphCell &c = kCells[i];
    if (keyboard && c.action != kNoAction) {
      const ChordCaps chord = ChordCaps::Bound(c.action);
      if (chord.key >= 0 && chord.modCount > 0) {
        ComposeChordCell(payload, c.padCell, chord);
        continue;
      }
    }
    const int art = keyboard ? c.ArtCell() : PadArtCell(pad_, i);
    if (art != c.padCell)
      payload.CopyCell(src, c.padCell, art);
  }
  return blob;
}

void Glyphs::DeclareChordCap(CsvBuilder &b, const char *posVar) {
  const ChordVarNames n = ChordVarNames::Of(posVar);
  b.var(FloatV{n.one.c_str(), kCapShown});
  b.var(FloatV{n.two.c_str(), kCapHidden});
  b.pos(AnimePos{n.mod.c_str(), 0, 0, 0, 0});
  b.pos(AnimePos{n.key.c_str(), 0, 0, 0, 0});
}

void Glyphs::EmitChordCap(CsvBuilder &b, const AnimeTexAbs &single,
                          const char *posVar, const char *xOffsetVar) {
  const auto at = [xOffsetVar](int x) {
    return xOffsetVar ? std::format("{}+{}", xOffsetVar, x) : std::string();
  };
  const auto place = [xOffsetVar](AnimeTexAbs &tex, const std::string &x) {
    if (xOffsetVar)
      tex.xExpr = x.c_str();
  };
  constexpr int kModUnits = int(kModInkX1Px - kModInkX0Px);
  constexpr int kKeyUnits = int(kKeyInkX1Px - kKeyInkX0Px);
  constexpr int kTallUnits = int(kInkY1Px - kInkY0Px);
  constexpr int kCell = int(GlyphSheet::kCellPx);
  const int bandX = single.x + single.w * int(kKeyInkX0Px) / kCell;
  const int bandW = single.w * kKeyUnits / kCell;
  const int bandY = single.y + single.h * int(kInkY0Px) / kCell;
  const int bandH = single.h * kTallUnits / kCell;
  const f32 scale =
      std::min(f32(bandW) / f32(kModUnits + kKeyUnits),
               f32(bandH) / f32(kTallUnits));
  const int modW = int(f32(kModUnits) * scale + 0.5f);
  const int keyW = int(f32(kKeyUnits) * scale + 0.5f);
  const int h = int(f32(kTallUnits) * scale + 0.5f);
  const int left = bandX + (bandW - modW - keyW) / 2;
  const int top = bandY + (bandH - h) / 2;
  const std::string singleX = at(single.x);
  if (h < kMinPairCapPx) {
    AnimeTexAbs alone = single;
    place(alone, singleX);
    b.tex(alone);
    return;
  }

  const ChordVarNames n = ChordVarNames::Of(posVar);
  AnimeTexAbs one = single;
  one.alphaExpr = n.one.c_str();
  place(one, singleX);
  b.tex(one);

  const HelpUv modUv = {n.modX.c_str(), n.modY.c_str(), n.modW.c_str(),
                        n.modH.c_str()};
  const HelpUv keyUv = {n.keyX.c_str(), n.keyY.c_str(), n.keyW.c_str(),
                        n.keyH.c_str()};
  AnimeTexAbs mod = single;
  mod.x = left;
  mod.y = top;
  mod.w = modW;
  mod.h = h;
  mod.alphaExpr = n.two.c_str();
  mod.helpUv = &modUv;
  const std::string modX = at(mod.x);
  place(mod, modX);
  b.tex(mod);
  AnimeTexAbs key = mod;
  key.x = left + modW;
  key.w = keyW;
  key.helpUv = &keyUv;
  const std::string keyX = at(key.x);
  place(key, keyX);
  b.tex(key);
}

void Glyphs::PushChordCap(D2AnimeTask &task, const char *posVar,
                          const HelpUv &uv, Action action) const {
  const auto set = [&](const char *u0, const char *v0, const char *u1,
                       const char *v1, const UVRect &r) {
    task.SetFloat(u0, r.u0);
    task.SetFloat(v0, r.v0);
    task.SetFloat(u1, r.u1);
    task.SetFloat(v1, r.v1);
  };
  set(uv.u0, uv.v0, uv.u1, uv.v1, ActionUV(action));

  const ChordVarNames n = ChordVarNames::Of(posVar);
  UVRect mod{}, key{};
  const bool pair = ChordUV(action, mod, key);
  if (pair) {
    set(n.modX.c_str(), n.modY.c_str(), n.modW.c_str(), n.modH.c_str(), mod);
    set(n.keyX.c_str(), n.keyY.c_str(), n.keyW.c_str(), n.keyH.c_str(), key);
  }
  task.SetFloat(n.one.c_str(), pair ? kCapHidden : kCapShown);
  task.SetFloat(n.two.c_str(), pair ? kCapShown : kCapHidden);
}

void Glyphs::ComposeChordCell(GlyphSheet &sheet, int cell,
                              const ChordCaps &chord) const {
  std::lock_guard lock(sheetMutex_);
  if (sheetRgba_.empty())
    sheetRgba_ = SheetPixels();
  if (sheetRgba_.empty())
    return;

  constexpr u32 kPitch = GlyphSheet::kCols * GlyphSheet::kCellPx;
  const auto image = [&](int art) {
    return CapImage{sheetRgba_.data(), kPitch,
                    GlyphSheet::CellInk(sheetRgba_, kPitch, art)};
  };
  CapImage caps[kMaxChordModifiers + 1];
  size_t count = 0;
  for (int i = 0; i < chord.modCount; ++i)
    caps[count++] = image(kModCellBase + chord.mods[i]);
  caps[count++] = image(kKeyCellBase + chord.key);

  constexpr u32 kPx = GlyphSheet::kCellPx;
  std::vector<u8> rgba(size_t(kPx) * kPx * 4, 0);
  const CapBox box = {kKeyInkX0Px, kInkY0Px, kKeyInkX1Px - kKeyInkX0Px,
                      kInkY1Px - kInkY0Px};
  const std::span<const CapImage> row(caps, count);
  if (!CapImage::DrawRow(row, rgba.data(), kPx, box, 1.0f))
    CapImage::DrawRow(row.last(1), rgba.data(), kPx, box, 1.0f);
  sheet.WriteCell(cell, rgba.data());
}

GlyphSet Glyphs::Wanted() const {
  if (LauncherBigPicture())
    return GlyphSet::Controller;
  const auto chosen = static_cast<GlyphSet>(bd::cvars::Get().glyph_set.Get());
  return chosen == GlyphSet::Auto ? lastDevice_ : chosen;
}

PadSet Glyphs::WantedPad() const {
  const auto chosen = static_cast<PadSet>(bd::cvars::Get().glyph_pad.Get());
  return chosen == PadSet::Auto ? autoPad_ : chosen;
}

void Glyphs::Tick() {
  auto &hid = *REX_INTERFACE(rex::hid::IInputSystem);
  InitOnce();

  // Drained every tick whether or not it is read, so a press made while the
  // keyboard was also busy cannot claim the next quiet frame.
  InputSources &in = InputSources::Get();
  const bool pad = in.TakePadInputSeen();
  const bool keyboard =
      (in.KeyboardEnabled() && hid.IsAnyKeyDown()) ||
      (in.MouseEnabled() && hid.IsAnyButtonDown());

  if (keyboard) {
    lastDevice_ = GlyphSet::Keyboard;
  } else if (pad) {
    lastDevice_ = GlyphSet::Controller;
    autoPad_ = HostPadSet();
    // A genuine pad press takes the menu pointer with it, wherever the cursor
    // stood. Mouse motion hands it back through MenuMouse::BeginFrame.
    MenuMouse::Get().SetMouseHasCursor(false);
  }

  const GlyphSet want = Wanted();
  const PadSet wantPad = WantedPad();
  const u32 bindGen = Bindings::Get().Generation();
  if (want != resolved_ || wantPad != pad_ || bindGen != bindGeneration_) {
    resolved_ = want;
    pad_ = wantPad;
    bindGeneration_ = bindGen;
    Apply();
  }

  // The providers cover every load made from here on, the stamps rewrite the
  // instances already in engine memory, including one that raced this very
  // change through the loader.
  sheetStamp_.Sync(kSheetKey, generation_, [this] { return ComposeSheet(); });
  PromptTextures::Get().Sync(generation_);
}

} // namespace bd::engine

// The one moment the Uv.csv bag exists and nothing has read a Help cell out of
// it yet: bdUiCharUvCacheAcquire polls the load to completion and calls this
// before handing the cache to anyone.
REX_DETOUR(bdUiCharUvCacheInit, u32, (u32 cache)) {
  const u32 result = original(cache);
  bd::engine::Glyphs::Get().Rebind();
  return result;
}
