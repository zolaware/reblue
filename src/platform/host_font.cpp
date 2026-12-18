/**
 * @file    platform/host_font.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "platform/host_font.h"

#define REBLUE_WINDOWS_GDI
#include "core/windows_lean.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>

#include <rex/string/text.h>

namespace bd::platform {

namespace {

constexpr DWORD kGlyphError = GDI_ERROR;
constexpr size_t kMetricCountOffset = 34;
constexpr size_t kMetricSize = 4;
constexpr i32 kBitsPerByte = 8;
// GGO_BITMAP pads each row to a DWORD.
constexpr i32 kRowAlignBits = 32;
constexpr i32 kHighBit = kBitsPerByte - 1;
constexpr f32 kFixedOne = 65536.0f;
constexpr u32 kFractionMask = 0xFFFF;
constexpr i32 kFractionBits = 16;

constexpr DWORD TableTag(const char (&tag)[5]) {
  return DWORD(u8(tag[0])) | DWORD(u8(tag[1])) << 8 |
         DWORD(u8(tag[2])) << 16 | DWORD(u8(tag[3])) << 24;
}

std::vector<u8> FontTable(HDC dc, DWORD tag) {
  const DWORD size = GetFontData(dc, tag, 0, nullptr, 0);
  if (size == kGlyphError)
    return {};
  std::vector<u8> table(size);
  GetFontData(dc, tag, 0, table.data(), size);
  return table;
}

u16 BigEndianU16(const std::vector<u8> &table, size_t offset) {
  if (offset + 1 >= table.size())
    return 0;
  return u16(table[offset] << 8 | table[offset + 1]);
}

} // namespace

struct HostFont::Impl {
  HDC dc = nullptr;
  HFONT font = nullptr;
  HGDIOBJ previous = nullptr;
  MAT2 stretch{};
  std::vector<u8> hmtx;
  u16 metricCount = 0;
  u32 unitsPerEm = 0;
  bool valid = false;
  std::mutex lock;
};

HostFont::HostFont(std::string_view face, i32 emPxX, i32 emPxY)
    : impl_(std::make_unique<Impl>()) {
  Impl &impl = *impl_;
  const std::wstring name = rex::string::ToWideString(face);
  impl.dc = CreateCompatibleDC(nullptr);
  impl.font = CreateFontW(-emPxY, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS,
                          CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
                          DEFAULT_PITCH, name.c_str());
  if (!impl.dc || !impl.font)
    return;
  impl.previous = SelectObject(impl.dc, impl.font);

  wchar_t selected[LF_FACESIZE] = {};
  GetTextFaceW(impl.dc, LF_FACESIZE, selected);
  OUTLINETEXTMETRICW metrics{};
  metrics.otmSize = sizeof(metrics);
  if (CompareStringOrdinal(selected, -1, name.c_str(), -1, TRUE) !=
          CSTR_EQUAL ||
      !GetOutlineTextMetricsW(impl.dc, sizeof(metrics), &metrics))
    return;

  impl.hmtx = FontTable(impl.dc, TableTag("hmtx"));
  impl.metricCount =
      BigEndianU16(FontTable(impl.dc, TableTag("hhea")), kMetricCountOffset);
  impl.unitsPerEm = metrics.otmEMSquare;

  const auto fixed = u32(std::lround(f32(emPxX) / f32(emPxY) * kFixedOne));
  impl.stretch.eM11.value = short(fixed >> kFractionBits);
  impl.stretch.eM11.fract = WORD(fixed & kFractionMask);
  impl.stretch.eM22.value = 1;
  impl.valid = impl.metricCount != 0 && impl.unitsPerEm != 0;
}

HostFont::~HostFont() {
  if (impl_->previous)
    SelectObject(impl_->dc, impl_->previous);
  if (impl_->font)
    DeleteObject(impl_->font);
  if (impl_->dc)
    DeleteDC(impl_->dc);
}

HostFont::operator bool() const { return impl_->valid; }

u32 HostFont::UnitsPerEm() const { return impl_->unitsPerEm; }

HostFont::Glyph HostFont::Render(char16_t ch) const {
  Glyph glyph;
  Impl &impl = *impl_;
  if (!impl.valid)
    return glyph;
  std::lock_guard guard(impl.lock);

  const wchar_t wide = wchar_t(ch);
  WORD index = 0;
  GetGlyphIndicesW(impl.dc, &wide, 1, &index, 0);
  const size_t record = std::min<size_t>(index, impl.metricCount - 1);
  glyph.advance = BigEndianU16(impl.hmtx, record * kMetricSize);

  GLYPHMETRICS metrics{};
  const DWORD size = GetGlyphOutlineW(impl.dc, wide, GGO_BITMAP, &metrics, 0,
                                      nullptr, &impl.stretch);
  if (size == kGlyphError || size == 0)
    return glyph;
  std::vector<u8> bits(size);
  GetGlyphOutlineW(impl.dc, wide, GGO_BITMAP, &metrics, size, bits.data(),
                   &impl.stretch);

  glyph.width = i32(metrics.gmBlackBoxX);
  glyph.height = i32(metrics.gmBlackBoxY);
  glyph.left = metrics.gmptGlyphOrigin.x;
  glyph.top = metrics.gmptGlyphOrigin.y;
  const i32 pitch = (glyph.width + kRowAlignBits - 1) / kRowAlignBits *
                    (kRowAlignBits / kBitsPerByte);
  glyph.pixels.assign(size_t(glyph.width) * glyph.height, 0);
  for (i32 y = 0; y < glyph.height; ++y) {
    const u8 *row = bits.data() + size_t(y) * pitch;
    for (i32 x = 0; x < glyph.width; ++x)
      glyph.pixels[size_t(y) * glyph.width + x] =
          (row[x / kBitsPerByte] >> (kHighBit - x % kBitsPerByte)) & 1;
  }
  return glyph;
}

} // namespace bd::platform
