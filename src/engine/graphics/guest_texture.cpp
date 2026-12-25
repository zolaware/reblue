/**
 * @file    engine/graphics/guest_texture.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/guest_texture.h"

#include <cstddef>
#include <cstring>

#include <rex/math.h>
#include <rex/memory/endian.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/texture.h>
#include <rex/xenos/format.h>

#include "core/mem.h"
#include "gpu/gpu.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

namespace xe = rex::xenos;

// Field values are transcribed from the stock UI atlases (d2anime\res\ic_item,
// camp\cfg\res\mark_config) and, for the format word, from the one shipped
// k_8_8_8_8 (map\...\dg03_cbr01).
constexpr size_t kHeaderOffset = 4;
constexpr size_t kHeaderBytes = 52;
constexpr size_t kPayloadOffset = 2048;
constexpr u32 kTexelBytes = 4;
constexpr u32 kTexelBytesLog2 = 2;
// The tiled footprint pads both axes to whole 32-block tiles, and the fetch
// constant states the padded width in units of 32 texels.
constexpr u32 kTileEdge = 32;

constexpr u32 kResourceCommon = 0x00000003;
constexpr u32 kResourceRefCount = 0x00000001;
constexpr u32 kFlushInit = 0xFFFF0000;
// Texture type fetch constant, tiled.
constexpr u32 kFetchTiledTexture = 0x80000002;
// k_8_8_8_8 with k8in32 endianness. The base address stays zero here, and
// XGOffsetBaseTextureAddress patches it in once the payload has been copied.
constexpr u32 kFetchFormat = 0x00000086;
// Identity swizzle, unsigned, no exponent bias, what every stock UI texture
// carries.
constexpr u32 kFetchSwizzle = 0x00000D10;
// 2D, no packed mip tail, mip address zero.
constexpr u32 kFetchDimension = 0x00000200;

struct LoadTextureResource {
  /* 0x00 */ u8 unk_0x00[0xBC];
  /* 0xBC */ be_u32 textureVa;
  /* 0xC0 */ u8 unk_0xC0[0x04];
  // DDS textures have no XPhysical data.
  /* 0xC4 */ be_u32 xphysicalData;
};
static_assert(offsetof(LoadTextureResource, textureVa) == 0xBC);
static_assert(offsetof(LoadTextureResource, xphysicalData) == 0xC4);

void PutBe32(std::vector<u8> &out, u32 v) {
  out.push_back(static_cast<u8>(v >> 24));
  out.push_back(static_cast<u8>(v >> 16));
  out.push_back(static_cast<u8>(v >> 8));
  out.push_back(static_cast<u8>(v));
}

void DecodeBcBlock(const u8 *block, u8 *dst, u32 pitch,
                   xe::TextureFormat format) {
  const bool bc1 = format == xe::TextureFormat::k_DXT1;
  const u8 *colors = block + (bc1 ? 0 : 8);
  const u16 c0 = u16(colors[0] | (colors[1] << 8));
  const u16 c1 = u16(colors[2] | (colors[3] << 8));
  const bool transparent = bc1 && c0 <= c1;
  u8 palette[4][4] = {{0, 0, 0, 255}, {0, 0, 0, 255},
                     {0, 0, 0, 255}, {0, 0, 0, u8(transparent ? 0 : 255)}};
  for (int ch = 0; ch < 3; ++ch) {
    constexpr int kShift[] = {11, 5, 0};
    constexpr int kMask[] = {31, 63, 31};
    const int a = ((c0 >> kShift[ch]) & kMask[ch]) * 255 / kMask[ch];
    const int b = ((c1 >> kShift[ch]) & kMask[ch]) * 255 / kMask[ch];
    palette[0][ch] = u8(a);
    palette[1][ch] = u8(b);
    palette[2][ch] = u8(transparent ? (a + b) / 2 : (2 * a + b) / 3);
    if (!transparent)
      palette[3][ch] = u8((a + 2 * b) / 3);
  }
  u8 alpha[8] = {block[0], block[1]};
  u64 alphaBits = 0;
  if (format == xe::TextureFormat::k_DXT4_5) {
    // BC3's short ramp reserves codes 6 and 7 for transparent and opaque.
    const int steps = alpha[0] > alpha[1] ? 7 : 5;
    alpha[7] = 255;
    for (int i = 1; i < steps; ++i)
      alpha[i + 1] = u8(((steps - i) * alpha[0] + i * alpha[1]) / steps);
    for (int i = 0; i < 6; ++i)
      alphaBits |= u64(block[2 + i]) << (8 * i);
  }

  for (u32 i = 0; i < 16; ++i) {
    const u32 row = i / 4, col = i % 4;
    u8 *pixel = dst + (size_t(row) * pitch + col) * 4;
    std::memcpy(pixel, palette[(colors[4 + row] >> (2 * col)) & 3], 4);
    if (format == xe::TextureFormat::k_DXT4_5)
      pixel[3] = alpha[(alphaBits >> (3 * i)) & 7];
    else if (format == xe::TextureFormat::k_DXT2_3)
      pixel[3] = u8(((block[i / 2] >> (4 * (i % 2))) & 15) * 17);
  }
}

} // namespace

GuestTextureFile SplitGuestTexture(std::span<const u8> blob) {
  if (blob.size() < kPayloadOffset)
    return {};
  const u32 payloadBytes = rex::memory::load_and_swap<u32>(blob.data());
  if (payloadBytes > blob.size() - kPayloadOffset)
    return {};
  return {.header = blob.subspan(kHeaderOffset, kHeaderBytes),
          .texels = blob.subspan(kPayloadOffset, payloadBytes)};
}

std::vector<u8> DecodeGuestUiTexture(std::span<const u8> blob, u32 width,
                                     u32 height) {
  const GuestTextureFile file = SplitGuestTexture(blob);
  if (file.texels.empty() || !width || !height)
    return {};

  u32 words[6];
  for (u32 i = 0; i < 6; ++i)
    words[i] = rex::memory::load_and_swap<u32>(blob.data() + 32 + i * 4);
  xe::TextureFetch fetch;
  std::memcpy(&fetch, words, sizeof(fetch));
  const auto format = fetch.format;
  const bool bc = format == xe::TextureFormat::k_DXT1 ||
                  format == xe::TextureFormat::k_DXT2_3 ||
                  format == xe::TextureFormat::k_DXT4_5;
  if (fetch.type != xe::FetchConstantType::kTexture || !fetch.tiled ||
      fetch.dimension != xe::DataDimension::k2DOrStacked ||
      fetch.size_2d.width + 1u != width || fetch.size_2d.height + 1u != height ||
      (!bc && format != xe::TextureFormat::k_8_8_8_8) ||
      fetch.endianness > (bc ? xe::Endian::k8in16 : xe::Endian::k8in32))
    return {};

  const u32 edge = bc ? 4 : 1;
  if (width % edge || height % edge)
    return {};
  const u32 blockBytes = xe::FormatInfo::Get(format)->GetBytesPerBlock();
  const u32 blockLog2 = rex::log2_floor(blockBytes);
  const u32 pitch = rex::RoundUp(width / edge, kTileEdge);
  u32 packedX = 0, packedY = 0, packedZ = 0;
  if (fetch.packed_mips)
    xe::GetPackedMipOffset(width, height, 1u, format, 0u, packedX, packedY,
                           packedZ);

  std::vector<u8> rgba(size_t(width) * height * 4);
  for (u32 y = 0; y < height / edge; ++y) {
    for (u32 x = 0; x < width / edge; ++x) {
      const i32 offset = xe::GetTiledOffset2D(
          i32(x + packedX), i32(y + packedY), pitch, blockLog2);
      if (offset < 0 || size_t(offset) + blockBytes > file.texels.size())
        return {};
      const u8 *src = file.texels.data() + offset;
      u8 *dst = rgba.data() + (size_t(y) * width + x) * edge * 4;
      u8 block[16];
      xe::CopySwapBlock(fetch.endianness, bc ? block : dst, src, blockBytes);
      if (bc)
        DecodeBcBlock(block, dst, width, format);
    }
  }
  return rgba;
}

std::vector<u8> ReadShippedUiTexture(std::string_view key, u32 width,
                                    u32 height) {
  const auto file = vfs::VFS::Get().Files().ReadShipped(vfs::Key::FromRelative(key));
  return file ? DecodeGuestUiTexture(file->bytes, width, height)
              : std::vector<u8>{};
}

// The tiling is the exact inverse of the native texture mirror's gather, with
// the same offset function, the same padded pitch and the same endian swap, so
// what the mirror reads back is what went in, texel for texel.
std::vector<u8> BuildGuestTexture(const std::vector<u8> &rgba, u32 width,
                                  u32 height) {
  const u32 pitch = rex::RoundUp(width, kTileEdge);
  const u32 tiledRows = rex::RoundUp(height, kTileEdge);
  const u32 payloadBytes = pitch * tiledRows * kTexelBytes;

  std::vector<u8> blob;
  blob.reserve(kPayloadOffset + payloadBytes);
  PutBe32(blob, payloadBytes);
  PutBe32(blob, kResourceCommon);
  PutBe32(blob, kResourceRefCount);
  PutBe32(blob, 0);          // Fence
  PutBe32(blob, 0);          // ReadFence
  PutBe32(blob, 0);          // Identifier
  PutBe32(blob, kFlushInit); // BaseFlush
  PutBe32(blob, kFlushInit); // MipFlush
  PutBe32(blob, kFetchTiledTexture | ((pitch / kTileEdge) << 22));
  PutBe32(blob, kFetchFormat);
  PutBe32(blob, (width - 1u) | ((height - 1u) << 13));
  PutBe32(blob, kFetchSwizzle);
  PutBe32(blob, 0); // no mip chain
  PutBe32(blob, kFetchDimension);
  blob.resize(kPayloadOffset + payloadBytes, 0);

  u8 *payload = blob.data() + kPayloadOffset;
  for (u32 y = 0; y < height; ++y) {
    for (u32 x = 0; x < width; ++x) {
      const i32 offset = xe::GetTiledOffset2D(
          static_cast<i32>(x), static_cast<i32>(y), pitch, kTexelBytesLog2);
      if (offset < 0 || static_cast<u32>(offset) + kTexelBytes > payloadBytes) {
        continue;
      }
      xe::CopySwapBlock(xe::Endian::k8in32, payload + offset,
                        rgba.data() + (size_t(y) * width + x) * kTexelBytes,
                        kTexelBytes);
    }
  }
  return blob;
}

} // namespace bd::engine

// The native malloc branch builds a D3DTexture outside every D3D create call.
REX_DETOUR(bdAllocRenderBuffer, u32,
           (u32 name, u32 texture, u32 data, u32 param, u32 outTexture,
            u32 outData)) {
  const u32 result = original(name, texture, data, param, outTexture, outData);
  if (result &&
      !bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(result)) {
    bd::gpu::NativeTexture::Create(result, bd::mem::cstr(name));
  }
  return result;
}

REX_DETOUR(LoadTexture__Release, u32, (u32 self)) {
  const auto *res = bd::mem::at<const bd::engine::LoadTextureResource>(self);
  if (res && u32(res->xphysicalData)) {
    bd::gpu::NativeTexture::Evict(res->textureVa);
  }
  return original(self);
}

// r25 is the texture struct address, r26 its XPhysical allocation. This free
// path of the preload table bypasses LoadTexture__Release.
REX_MIDASM_HOOK(bdPreloadTableFreeTextureHook, (u32 textureVa, u32 physical)) {
  if (physical)
    bd::gpu::NativeTexture::Evict(textureVa);
}
REX_MIDASM_AT(bdPreloadTableFreeTextureHook, kbdPreloadTableFreeTextureHook,
              before, r25, r26);
