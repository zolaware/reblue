/**
 * @file    gpu/constant_buffers.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/constant_buffers.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>

#include <rex/kernel/title_runtime.h>
#include <rex/math.h>
#include <rex/memory/endian.h>
#include <rex/platform.h>
#include <rex/platform/perf.h>
#include <rex/types.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "core/mem.h"
#include "generated/shaders/shared_constants.h"
#include "gpu/d3d.h"
#include "gpu/device.h"
#include "gpu/format.h"
#include "gpu/frame.h"
#include "gpu/host_heap.h"

#if defined(REX_ARCH_AMD64)
#include <immintrin.h>
#endif

namespace bd::gpu {

namespace {

#define REBLUE_ASSERT_SHADER_OFFSET(field, name)                                \
  static_assert(offsetof(SharedConstants, field) ==                            \
                offsetof(rex::shader::SharedConstants, name))
REBLUE_ASSERT_SHADER_OFFSET(booleansArr, g_BooleansArray);
REBLUE_ASSERT_SHADER_OFFSET(vertexInputTypes, g_VertexInputTypes);
REBLUE_ASSERT_SHADER_OFFSET(pixelScaleInvX, g_PixelScaleInv);
REBLUE_ASSERT_SHADER_OFFSET(shadowComparisonSlots, g_ShadowComparisonSlots);
REBLUE_ASSERT_SHADER_OFFSET(shadowNearIndex, g_ShadowNearIndex);
REBLUE_ASSERT_SHADER_OFFSET(shadowNearBand, g_ShadowNearBand);
REBLUE_ASSERT_SHADER_OFFSET(shadowPcfScale, g_ShadowPcfScale);
REBLUE_ASSERT_SHADER_OFFSET(shadowNearUV, g_ShadowNearUV);
REBLUE_ASSERT_SHADER_OFFSET(shadowNearDepth, g_ShadowNearDepth);
REBLUE_ASSERT_SHADER_OFFSET(halfPixelOffsetX, g_HalfPixelOffset);
REBLUE_ASSERT_SHADER_OFFSET(alphaTestReference, g_AlphaTestReference);
REBLUE_ASSERT_SHADER_OFFSET(alphaTestFunction, g_AlphaTestFunction);
REBLUE_ASSERT_SHADER_OFFSET(vertexIndexOffset, g_VertexIndexOffset);
REBLUE_ASSERT_SHADER_OFFSET(vertexIndexMin, g_VertexIndexMin);
REBLUE_ASSERT_SHADER_OFFSET(vertexIndexMax, g_VertexIndexMax);
REBLUE_ASSERT_SHADER_OFFSET(pointSize, g_PointSize);
REBLUE_ASSERT_SHADER_OFFSET(pointSizeMin, g_PointSizeMin);
REBLUE_ASSERT_SHADER_OFFSET(pointSizeMax, g_PointSizeMax);
#undef REBLUE_ASSERT_SHADER_OFFSET
// No shader reads the fetch constants, which are last.
static_assert(sizeof(SharedConstants) ==
              offsetof(rex::shader::SharedConstants, g_TextureFetchConstants));

constexpr u32 kCBVAlignment = 256;

constexpr u32 kUploadChunkSize = 16 * 1024 * 1024;

// Shaders index the whole register window, so every upload holds all of it.
constexpr u32 kConstantRegisterCount = 256;
constexpr u32 kConstantBlockBytes = kConstantRegisterCount * 16;

struct UploadChunk {
  NRIPtr<nri::Buffer> buffer;
  // Covers one alignment step, so a root descriptor offset can reach every
  // aligned position in the chunk.
  NRIPtr<nri::Descriptor> view;
  u8 *mapped = nullptr;
  u64 gpuBase = 0;
};

// Rewound only after the fence of its frame slot.
struct FrameUpload {
  std::vector<UploadChunk> chunks;
  u32 chunkIndex = 0;
  u32 chunkOffset = 0;
  u32 peakChunkCount = 0;
};

// The setters flag a slot on every call, changed or not. Sampler slots are
// never reclaimed, so a cached index stays valid until device teardown.
struct SamplerSlotCache {
  u8 fc[sizeof(TextureFetchConstant)]{};
  u32 sampler = 0;
  i32 aniso = -1;
  bool clamp3d = false;
  bool valid = false;
};

struct TextureSlotCache {
  const GuestTexture *bound[16]{};
  u32 texture2D[16]{};
  u32 texture3D[16]{};
  u32 textureCube[16]{};
  u32 sampledSlots = 0;
  u32 comparisonSlots = 0;
  u32 clamp3DSlots = 0;
  u64 generation = 0;
  const GuestTexture *renderTarget = nullptr;
  const GuestTexture *depthStencil = nullptr;
  bool valid = false;

  void Recompute(const VideoState &vs, u32 i);
};

struct ConstantShadow {
  alignas(16) u8 bytes[kConstantBlockBytes];
  bool valid = false;
  bool bound = false;
};

struct UploadState {
  FrameUpload frames[kNumFrames];
  ConstantShadow vsShadow;
  ConstantShadow psShadow;
  bool psPinned = false;
  u32 cursor = 0;
  SharedConstants shared{};
  SharedConstants lastUploaded{};
  SamplerSlotCache samplerSlots[16];
  // m_Mask[2] fetch bits, kept until that slot is next sampled.
  u64 fetchPending = 0;
  TextureSlotCache textureSlots;
  u32 samplerSampledSlots = 0;
  u32 samplerClamp3DSlots = 0;
  i32 samplerAniso = -1;
  bool samplersValid = false;
  bool slot0Prefiltered = false;
  bool sharedBound = false;
  bool ready = false;
};

UploadState &upload_state() {
  static UploadState s;
  return s;
}

std::atomic<f32> g_shadowPcfScale{1.0f};

bool CreateChunk(UploadChunk &chunk) {
  UploadChunk created;
  created.buffer = CreateHostBuffer({.size = kUploadChunkSize,
                                     .usage = nri::BufferUsageBits::CONSTANT |
                                              nri::BufferUsageBits::VERTEX |
                                              nri::BufferUsageBits::INDEX},
                                    nri::MemoryLocation::HOST_UPLOAD,
                                    "cb-upload-chunk");
  if (!created.buffer)
    return false;
  created.view =
      CreateHostBufferView({.buffer = created.buffer.get(),
                            .type = nri::BufferView::CONSTANT_BUFFER,
                            .size = kCBVAlignment},
                           "cb-upload-chunk");
  if (!created.view)
    return false;
  const auto &nri = NRIInterface::Get();
  created.mapped = static_cast<u8 *>(
      nri.MapBuffer(*created.buffer, 0, nri::WHOLE_SIZE));
  if (!created.mapped) {
    REXBD_ERROR("constant_buffers: mapping a {} MiB chunk failed",
                kUploadChunkSize / (1024 * 1024));
    return false;
  }
  created.gpuBase = nri.GetBufferDeviceAddress(*created.buffer);
  chunk = std::move(created);
  return true;
}

ConstantAllocation Allocate(UploadState &s, u32 size, u32 alignment) {
  if (!s.ready)
    return {};
  if (size > kUploadChunkSize) {
    REXBD_ERROR("constant_buffers: single allocation {} exceeds chunk size {}",
             size, kUploadChunkSize);
    return {};
  }
  FrameUpload &up = s.frames[s.cursor];
  u32 off = rex::RoundUpPow2(up.chunkOffset, alignment);
  if (off + size > kUploadChunkSize) {
    ++up.chunkIndex;
    off = 0;
  }
  if (up.chunks.size() <= up.chunkIndex) {
    up.chunks.resize(up.chunkIndex + 1);
  }
  auto &chunk = up.chunks[up.chunkIndex];
  if (!chunk.buffer) {
    if (!CreateChunk(chunk))
      return {};
    const u32 total = up.chunkIndex + 1;
    if (total > up.peakChunkCount) {
      up.peakChunkCount = total;
      REXBD_DEBUG("constant_buffers: slot {} grew to {} chunk(s) ({} MiB total)",
               s.cursor, total, total * (kUploadChunkSize / (1024 * 1024)));
    }
  }
  up.chunkOffset = off + size;
  ConstantAllocation a;
  a.memory = chunk.mapped + off;
  a.ref = {chunk.buffer.get(), off};
  a.view = chunk.view.get();
  a.gpuAddress = chunk.gpuBase + off;
  a.size = size;
  return a;
}

// Xenos computes 0 * NaN as 0, so NaN constants are flushed to 0. Returns
// whether dst changed.
bool CopyByteSwap32FlushNaN(u8 *dst, u32 guest_va, u32 size) {
  const auto *src = bd::mem::at<const u32>(guest_va);
  if (!src) {
    std::memset(dst, 0, size);
    return true;
  }
  const u32 count = size / sizeof(u32);
  auto *out = reinterpret_cast<u32 *>(dst);
  u32 i = 0;
  u32 changed = 0;
#if defined(REX_ARCH_AMD64)
  __m128i changed_bits = _mm_setzero_si128();
  const __m128i abs_mask = _mm_set1_epi32(0x7FFFFFFF);
  const __m128i inf_bits = _mm_set1_epi32(0x7F800000);
  for (; i + 4 <= count; i += 4) {
    __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(src + i));
    v = _mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8));
    v = _mm_shufflelo_epi16(v, _MM_SHUFFLE(2, 3, 0, 1));
    v = _mm_shufflehi_epi16(v, _MM_SHUFFLE(2, 3, 0, 1));
    const __m128i is_nan =
        _mm_cmpgt_epi32(_mm_and_si128(v, abs_mask), inf_bits);
    v = _mm_andnot_si128(is_nan, v);
    auto *lane = reinterpret_cast<__m128i *>(out + i);
    changed_bits =
        _mm_or_si128(changed_bits, _mm_xor_si128(v, _mm_loadu_si128(lane)));
    _mm_storeu_si128(lane, v);
  }
  if (_mm_movemask_epi8(_mm_cmpeq_epi8(changed_bits, _mm_setzero_si128())) !=
      0xFFFF)
    changed = 1;
#endif
  for (; i < count; ++i) {
    const u32 v = rex::byte_swap(src[i]);
    const u32 flushed = (v & 0x7FFFFFFFu) > 0x7F800000u ? 0u : v;
    changed |= flushed ^ out[i];
    out[i] = flushed;
  }
  return changed != 0;
}

} // namespace

void Video::SetShadowPcfScale(f32 scale) {
  g_shadowPcfScale.store(scale, std::memory_order_relaxed);
}

void InitConstantBuffers() {
  auto &s = upload_state();
  if (s.ready)
    return;
  s.cursor = 0;
  for (auto &up : s.frames) {
    up.chunkIndex = 0;
    up.chunkOffset = 0;
    up.peakChunkCount = 0;
  }
  for (auto &slot : s.samplerSlots)
    slot.valid = false;
  s.samplersValid = false;
  s.textureSlots.valid = false;
  InvalidateConstantBindings();
  s.ready = true;
}

void ResetFrame(u32 slot) {
  auto &s = upload_state();
  if (!s.ready)
    return;
  s.cursor = slot;
  FrameUpload &up = s.frames[slot];
  up.chunkIndex = 0;
  up.chunkOffset = 0;
}

void InvalidateConstantBindings() {
  auto &s = upload_state();
  s.vsShadow.bound = false;
  s.psShadow.bound = false;
  s.sharedBound = false;
}

void ResetConstantShadows() {
  auto &s = upload_state();
  s.vsShadow.valid = false;
  s.psShadow.valid = false;
  for (auto &slot : s.samplerSlots)
    slot.valid = false;
  s.samplersValid = false;
  s.textureSlots.valid = false;
  InvalidateConstantBindings();
}

namespace {

// bd_blur_ps computes uv = c50.xy * (ndc + 1), so c50.xy must be 0.5. Other
// pixel shaders use c50 as material data.
constexpr u32 kScreenUVScaleRegByteOffset = 50 * 16;
bool NeedsScreenUVScalePin() {
  const auto *ps = bd::gpu::state().pipelineState.pixelShader;
  return bd::gpu::ShaderHash(ps) == kBDBlurPSHash;
}

void PinScreenUVScaleReg(u8 *block) {
  auto *reg = reinterpret_cast<float *>(block + kScreenUVScaleRegByteOffset);
  reg[0] = 0.5f;
  reg[1] = 0.5f;
}

constexpr u32 kGroupBytes = 4 * 16;

constexpr u32 kSamplerSlotCount = 16;
constexpr u64 kSampledFetchPendingBits =
    ((1ull << kSamplerSlotCount) - 1)
    << (kFetchPendingSlot0Bit + 1 - kSamplerSlotCount);

void RefreshShadow(ConstantShadow &shadow, u32 block_guest, u64 groups) {
  if (!shadow.valid) {
    CopyByteSwap32FlushNaN(shadow.bytes, block_guest, kConstantBlockBytes);
    shadow.valid = true;
    shadow.bound = false;
    return;
  }
  while (groups) {
    const u32 group = static_cast<u32>(std::countl_zero(groups));
    if (CopyByteSwap32FlushNaN(shadow.bytes + group * kGroupBytes,
                               block_guest + group * kGroupBytes, kGroupBytes))
      shadow.bound = false;
    groups &= ~(1ull << (63 - group));
  }
}

void TextureSlotCache::Recompute(const VideoState &vs, u32 i) {
  GuestTexture *bound_texture = vs.textures[i];
  const u32 bit = 1u << i;
  bound[i] = bound_texture;
  texture2D[i] = kNullTexture2DDescriptorIndex;
  texture3D[i] = kNullTexture3DDescriptorIndex;
  textureCube[i] = kNullTextureCubeDescriptorIndex;
  sampledSlots &= ~bit;
  comparisonSlots &= ~bit;
  clamp3DSlots &= ~bit;

  const GuestTexture *tex = SampledTexture(vs, bound_texture);
  if (tex && tex->descriptorIndex != kInvalidDescriptorIndex) {
    switch (tex->viewDimension) {
    case TextureDimension::k3D:
      texture3D[i] = tex->descriptorIndex;
      // On Xenos a 2D fetch of a volume reads its first slice.
      if (tex->companion2D &&
          tex->companion2D->descriptorIndex != kInvalidDescriptorIndex) {
        texture2D[i] = tex->companion2D->descriptorIndex;
      }
      break;
    case TextureDimension::kCube:
      textureCube[i] = tex->descriptorIndex;
      break;
    case TextureDimension::k2D:
    case TextureDimension::kUnknown:
      texture2D[i] = tex->descriptorIndex;
      if (vs.shadow_comparison_supported &&
          tex->format == kDepthStencilFormat && tex->sampleCount == 1)
        comparisonSlots |= bit;
      // BD binds its static reflection cubes as a 2D atlas, and the water and
      // glass shaders fetch the slot as a cube.
      if (tex->companionCube &&
          tex->companionCube->descriptorIndex != kInvalidDescriptorIndex) {
        textureCube[i] = tex->companionCube->descriptorIndex;
      }
      break;
    }
    sampledSlots |= bit;
    if (tex->viewDimension == TextureDimension::k3D)
      clamp3DSlots |= bit;
  }
}

} // namespace

ConstantAllocation UploadVSConstants(u32 device_guest, u64 groups) {
  REX_PROFILE_SCOPE("UploadVSConstants");
  auto &s = upload_state();
  if (!device_guest)
    return {};
  RefreshShadow(s.vsShadow,
                device_guest + offsetof(D3DDevice, vsFloatConstants), groups);
  if (s.vsShadow.bound)
    return {};
  auto alloc = Allocate(s, kConstantBlockBytes, kCBVAlignment);
  if (!alloc.memory)
    return {};
  std::memcpy(alloc.memory, s.vsShadow.bytes, kConstantBlockBytes);
  s.vsShadow.bound = true;
  return alloc;
}

ConstantAllocation UploadPSConstants(u32 device_guest, u64 groups) {
  REX_PROFILE_SCOPE("UploadPSConstants");
  auto &s = upload_state();
  if (!device_guest)
    return {};
  RefreshShadow(s.psShadow,
                device_guest + offsetof(D3DDevice, psFloatConstants), groups);
  const bool pin = NeedsScreenUVScalePin();
  if (s.psShadow.bound && s.psPinned == pin)
    return {};
  auto alloc = Allocate(s, kConstantBlockBytes, kCBVAlignment);
  if (!alloc.memory)
    return {};
  std::memcpy(alloc.memory, s.psShadow.bytes, kConstantBlockBytes);
  if (pin)
    PinScreenUVScaleReg(alloc.memory);
  s.psShadow.bound = true;
  s.psPinned = pin;
  return alloc;
}

ConstantAllocation UploadSharedConstants(u32 device_guest) {
  REX_PROFILE_SCOPE("UploadSharedConstants");
  auto &s = upload_state();
  if (!s.ready)
    return {};
  // SamplerCache::Decode reads bd.anisotropy, so a live change must miss the
  // per-slot cache.
  const i32 aniso_now = bd::cvars::Get().anisotropy.Get();

  auto &vs = bd::gpu::state();
  auto *device_p = bd::mem::at<D3DDevice>(device_guest);

  const u64 generation = GuestTexture::SampleGeneration();
  auto &c = s.textureSlots;
  u32 dirty = 0;
  if (!c.valid || c.generation != generation ||
      c.renderTarget != vs.render_target || c.depthStencil != vs.depth_stencil) {
    dirty = 0xFFFFu;
  } else {
    for (u32 i = 0; i < 16; ++i) {
      if (c.bound[i] != vs.textures[i])
        dirty |= 1u << i;
    }
  }
  for (u32 slots = dirty; slots; slots &= slots - 1)
    c.Recompute(vs, static_cast<u32>(std::countr_zero(slots)));
  c.generation = generation;
  c.renderTarget = vs.render_target;
  c.depthStencil = vs.depth_stencil;
  c.valid = true;

  if (dirty || s.slot0Prefiltered) {
    std::memcpy(s.shared.texture2DIndices, c.texture2D, sizeof(c.texture2D));
    std::memcpy(s.shared.texture3DIndices, c.texture3D, sizeof(c.texture3D));
    std::memcpy(s.shared.textureCubeIndices, c.textureCube,
                sizeof(c.textureCube));
  }
  const bool refill_samplers = !s.samplersValid ||
                               s.samplerSampledSlots != c.sampledSlots ||
                               s.samplerClamp3DSlots != c.clamp3DSlots ||
                               s.samplerAniso != aniso_now;
  if (refill_samplers)
    std::fill(std::begin(s.shared.samplerIndices),
              std::end(s.shared.samplerIndices), 0u);
  s.samplerSampledSlots = c.sampledSlots;
  s.samplerClamp3DSlots = c.clamp3DSlots;
  s.samplerAniso = aniso_now;
  s.samplersValid = device_p != nullptr;

  // The sampler state setters run their recompiled bodies and flag each write
  // in m_Mask[2]. The hooked draws replace the prologue that cleared those
  // bits.
  if (device_p) {
    const u64 guest_pending = u64(device_p->m_Mask[2]);
    if (const u64 fetch = guest_pending & kSampledFetchPendingBits) {
      s.fetchPending |= fetch;
      device_p->m_Mask[2] = guest_pending & ~kSampledFetchPendingBits;
    }
    for (u32 slots = c.sampledSlots; slots; slots &= slots - 1) {
      const u32 i = static_cast<u32>(std::countr_zero(slots));
      const u64 pending_bit = 1ull << (kFetchPendingSlot0Bit - i);
      const bool flagged = (s.fetchPending & pending_bit) != 0;
      if (!refill_samplers && !flagged)
        continue;
      const auto &fc_be = device_p->fetchConstants[i];
      const bool clamp3d = (c.clamp3DSlots >> i) & 1u;
      auto &sc = s.samplerSlots[i];
      s.fetchPending &= ~pending_bit;
      if (sc.valid && sc.clamp3d == clamp3d && sc.aniso == aniso_now &&
          (!flagged || std::memcmp(sc.fc, &fc_be, sizeof(sc.fc)) == 0)) {
        s.shared.samplerIndices[i] = sc.sampler;
      } else {
        auto desc = SamplerCache::Decode(fc_be.Decode());

        // Fur volumes hold shell depth in W, where WRAP would blend in the tip
        // layer.
        if (clamp3d) {
          desc.addressModes.w = nri::AddressMode::CLAMP_TO_EDGE;
        }
        const u32 resolved = vs.sampler_cache.SlotLocked(desc);
        std::memcpy(sc.fc, &fc_be, sizeof(sc.fc));
        sc.sampler = resolved;
        sc.aniso = aniso_now;
        sc.clamp3d = clamp3d;
        sc.valid = true;
        s.shared.samplerIndices[i] = resolved;
      }
    }
  }
  s.slot0Prefiltered = vs.prefiltered_slot0 != nullptr;
  if (s.slot0Prefiltered)
    s.shared.texture2DIndices[0] = vs.prefiltered_slot0->descriptorIndex;

  // The shaders read one 256-bit register file, VS at 0 to 127 and PS at 128 to
  // 255.
  if (device_guest) {
    const auto *device = bd::mem::at<const D3DDevice>(device_guest);
    for (u32 i = 0; i < 4; ++i) {
      s.shared.booleansArr[i] = device ? u32(device->vsBoolConstants[i]) : 0u;
      s.shared.booleansArr[4 + i] =
          device ? u32(device->psBoolConstants[i]) : 0u;
    }
  }

  float target_kx = 1.0f;
  float target_ky = 1.0f;
  bd::gpu::BoundTargetScale(vs, target_kx, target_ky);
  s.shared.pixelScaleInvX = 1.0f / target_kx;
  s.shared.pixelScaleInvY = 1.0f / target_ky;

  s.shared.alphaTestReference = bd::gpu::Video::AlphaThreshold();
  s.shared.alphaTestFunction = vs.pipelineState.alphaTest
                                   ? rex::xenos::CompareFunction::kGreaterEqual
                                   : rex::xenos::CompareFunction::kAlways;
  s.shared.vertexInputTypes =
      vs.pipelineState.vertexDeclaration->vertexInputTypes;

  s.shared.shadowPcfScale = g_shadowPcfScale.load(std::memory_order_relaxed);
  s.shared.shadowComparisonSlots = c.comparisonSlots;
  s.shared.shadowNearBand = 0.0f;
  if (const auto &nearMap = vs.sun_shadow_near; nearMap.texture) {
    const GuestTexture *sampled = SampledTexture(vs, nearMap.texture);
    if (sampled && sampled->descriptorIndex != kInvalidDescriptorIndex) {
      s.shared.shadowNearIndex = sampled->descriptorIndex;
      s.shared.shadowNearBand = nearMap.band;
      std::copy_n(nearMap.uv, 4, s.shared.shadowNearUV);
      std::copy_n(nearMap.depth, 2, s.shared.shadowNearDepth);
    }
  }

  // The viewport's extent, not the target's, sets the NDC to pixel mapping this
  // cancels.
  const float host_vp_w = vs.viewport.width * target_kx;
  const float host_vp_h = vs.viewport.height * target_ky;
  s.shared.blitHalfPixelOffsetX = host_vp_w > 0.0f ? 1.0f / host_vp_w : 0.0f;
  s.shared.blitHalfPixelOffsetY = host_vp_h > 0.0f ? -1.0f / host_vp_h : 0.0f;

  if (s.sharedBound &&
      std::memcmp(&s.shared, &s.lastUploaded, sizeof(SharedConstants)) == 0) {
    return {};
  }

  auto alloc = Allocate(s, sizeof(SharedConstants), kCBVAlignment);
  if (!alloc.memory)
    return {};
  std::memcpy(alloc.memory, &s.shared, sizeof(SharedConstants));
  s.lastUploaded = s.shared;
  s.sharedBound = true;
  return alloc;
}

void ByteSwap32ToHost(u8 *dst, u32 guest_va, u32 size) {
  const auto *src = bd::mem::at<const u32>(guest_va);
  if (!src) {
    std::memset(dst, 0, size);
    return;
  }
  rex::memory::copy_and_swap_32_unaligned(dst, src, size / sizeof(u32));
}

ConstantAllocation UploadGuestBytes(u32 guest_va, u32 size, u32 alignment) {
  auto &s = upload_state();
  if (!s.ready || !guest_va || !size)
    return {};
  auto alloc = Allocate(s, size, alignment);
  if (!alloc.memory)
    return {};
  const auto *src = bd::mem::at<const u8>(guest_va);
  if (!src) {
    REXBD_WARN("constant_buffers: UploadGuestBytes translate failed for "
            "guest_va={:#x}",
            guest_va);
    return {};
  }
  std::memcpy(alloc.memory, src, size);
  return alloc;
}

ConstantAllocation UploadHostBytes(const void *host_data, u32 size,
                                   u32 alignment) {
  auto &s = upload_state();
  if (!s.ready || !host_data || !size)
    return {};
  auto alloc = Allocate(s, size, alignment);
  if (!alloc.memory)
    return {};
  std::memcpy(alloc.memory, host_data, size);
  return alloc;
}

} // namespace bd::gpu
