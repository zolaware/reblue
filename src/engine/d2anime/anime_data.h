/**
 * @file    engine/d2anime/anime_data.h
 * @brief       One d2anime timeline and the variable bag its CSV layout binds
 *              against.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/kernel/types/memory.h>
#include <rex/types.h>

#include "engine/object.h"

namespace bd::engine {

struct AnimeData_t;

struct AnimeElement_t {
  /* 0x00 */ u8 _pad00[0xC4];
  /* 0xC4 */ rex::kernel::be_ptr<AnimeData_t> childAnime;
  /* 0xC8 */ be_f32 timer;
};
static_assert(offsetof(AnimeElement_t, childAnime) == 0xC4);
static_assert(offsetof(AnimeElement_t, timer) == 0xC8);

struct AnimeChainNode_t {
  /* 0x00 */ u8 _pad00[0x4C];
  /* 0x4C */ rex::kernel::GuestStdVector<rex::kernel::be_ptr<AnimeElement_t>,
                                         rex::kernel::GuestStdVectorLayout::kWithAllocator> elements;
};
static_assert(offsetof(AnimeChainNode_t, elements) == 0x4C);

struct AnimeData_t {
  /* 0x000 */ u8 _pad000[0xBC];
  /* 0x0BC */ rex::kernel::GuestStdVector<u32, rex::kernel::GuestStdVectorLayout::kWithAllocator> varTracks;
  /* 0x0CC */ u8 _pad0CC[0x138 - 0xCC];
  /* 0x138 */ be_f32 length;
  /* 0x13C */ be_i32 state;
  /* 0x140 */ u8 _pad140[0x150 - 0x140];
  /* 0x150 */ be_f32 frame;
  /* 0x154 */ be_f32 speed;
  /* 0x158 */ u8 _pad158[0x160 - 0x158];
  /* 0x160 */ be_i32 childEnabled;
  /* 0x164 */ u8 _pad164[0x174 - 0x164];
  /* 0x174 */ rex::kernel::GuestStdVector<rex::kernel::be_ptr<AnimeChainNode_t>,
                                          rex::kernel::GuestStdVectorLayout::kWithAllocator> activeChain;
  /* 0x184 */ u8 _pad184[0x1C4 - 0x184];
};
static_assert(offsetof(AnimeData_t, varTracks) == 0x0BC);
static_assert(offsetof(AnimeData_t, length) == 0x138);
static_assert(offsetof(AnimeData_t, state) == 0x13C);
static_assert(offsetof(AnimeData_t, frame) == 0x150);
static_assert(offsetof(AnimeData_t, speed) == 0x154);
static_assert(offsetof(AnimeData_t, childEnabled) == 0x160);
static_assert(offsetof(AnimeData_t, activeChain) == 0x174);
REX_STATIC_ASSERT_SIZE(AnimeData_t, 0x1C4);

class AnimeData : public Object {
public:
  AnimeData() = default;
  explicit AnimeData(u32 address) : Object(address) {}

  static constexpr f32 kFirstFrame = 1.0f;

  f32 Length() const;
  f32 Frame() const;

  // The plain field write. AnimeData__SetAnimTime recurses into every child
  // anime, which a caller seeking the whole tree wants instead.
  bool SetFrame(f32 v);

  f32 Speed() const;
  bool SetSpeed(f32 v);

  void SyncActiveChain();
  void ApplyVarTracks(f32 frame);

  // Engine tokens only. User-facing text goes through SetText, which skips the
  // Shift-JIS widener.
  void SetString(const char *name, const char *value);
  void SetTextU16(const char *name, std::u16string_view text);
  void SetText(const char *name, std::string_view utf8);
  void SetColor(const char *name, u32 rgba);
  void SetFloat(const char *name, double value);

  std::optional<f32> Float(const char *name) const;

  // The AnimeVar_t address, zero when the layout has no such variable.
  u32 FindVar(const char *name) const;

  static std::vector<std::string> WrapText(std::string_view utf8,
                                           int fontWidth, f32 maxWidth,
                                           size_t maxLines);

  // Drawn width of the text in the active font at fontWidth.
  static f32 TextWidth(std::u16string_view text, f64 fontWidth);
};

} // namespace bd::engine
