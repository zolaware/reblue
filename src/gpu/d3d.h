/**
 * @file    gpu/d3d.h
 * @brief   Byte-accurate guest layouts for the guest D3D9 SDK objects the
 *          recompiled BD engine reads/writes.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 *
 * Must match the guest layout byte-for-byte at the offsets the engine
 * accesses, or accessors like D3DTexture_GetLevelDesc decode garbage and
 * crash D3D12. Layouts recovered from the guest binary (D3DResource ord 933,
 * D3DTexture ord 2657, D3DSurface ord 2525, D3DVertexBuffer ord 1936,
 * D3DIndexBuffer ord 1937, D3DVertexShader ord 1641, D3DPixelShader ord 1263,
 * D3DVertexDeclaration ord 934, GPUTEXTURE_FETCH_CONSTANT ord 853). Only
 * host-accessed fields are named.
 */
#pragma once

#include <cstddef>
#include <rex/kernel/memory_view.h>
#include <rex/memory/endian.h>
#include <rex/types.h>
#include <rex/xenos/fetch.h>

namespace bd::gpu {

// D3DResource::Common holds the base type in its low 4 bits.
enum class D3DResourceType : u32 {
  kVertexBuffer = 1,
  kIndexBuffer = 2,
  kTexture = 3,
  kSurface = 4,
};

// D3DResource_GetType returns these for a volume or cube fetch constant. Common
// holds kTexture for both.
constexpr u32 kGetTypeVolumeTexture = 0x11;
constexpr u32 kGetTypeCubeTexture = 0x12;

struct D3DResource {
  be_u32 Common;
  be_u32 ReferenceCount;
  be_u32 Fence;
  be_u32 ReadFence;
  be_u32 Identifier;
  be_u32 BaseFlush;
};
REX_STATIC_ASSERT_SIZE(D3DResource, 0x18);

struct D3DViewport9 {
  be_u32 X;
  be_u32 Y;
  be_u32 Width;
  be_u32 Height;
  be_f32 MinZ;
  be_f32 MaxZ;
};
REX_STATIC_ASSERT_SIZE(D3DViewport9, 0x18);

struct D3DRect {
  be_i32 left;
  be_i32 top;
  be_i32 right;
  be_i32 bottom;
};
REX_STATIC_ASSERT_SIZE(D3DRect, 0x10);

// The Xenos texture fetch constant. Textures reblue creates leave it zero,
// since their accessors are hooked.
struct TextureFetchConstant {
  be_u32 dword[6];

  rex::xenos::TextureFetch Decode() const {
    rex::xenos::TextureFetch fetch{};
    rex::memory::copy_and_swap_32_unaligned(&fetch, dword, 6);
    return fetch;
  }
};
REX_STATIC_ASSERT_SIZE(TextureFetchConstant, 0x18);

struct D3DTexture {
  D3DResource resource;
  be_u32 MipFlush;
  TextureFetchConstant Format;
};
REX_STATIC_ASSERT_SIZE(D3DTexture, 0x34);
static_assert(offsetof(D3DTexture, Format) == 0x1C);

// SizeBits holds width - 1 in bits 31 to 18 and height - 1 in bits 17 to 3.
struct D3DSurface {
  D3DResource resource;
  be_u32 SurfaceInfo;
  be_u32 DepthInfo;
  be_u32 HiControl;
  be_u32 SizeBits;
  be_u32 Format;
  be_u32 Size;
};
REX_STATIC_ASSERT_SIZE(D3DSurface, 0x30);

struct D3DSurfaceDesc {
  be_u32 Format;
  be_u32 Type;
  be_u32 Usage;
  be_u32 Pool;
  be_u32 MultiSampleType;
  be_u32 MultiSampleQuality;
  be_u32 Width;
  be_u32 Height;
};
REX_STATIC_ASSERT_SIZE(D3DSurfaceDesc, 0x20);

struct D3DVolumeDesc {
  be_u32 Format;
  be_u32 Type;
  be_u32 Usage;
  be_u32 Pool;
  be_u32 Width;
  be_u32 Height;
  be_u32 Depth;
};
REX_STATIC_ASSERT_SIZE(D3DVolumeDesc, 0x1C);

struct D3DLockedRect {
  be_u32 Pitch;
  be_u32 pBits;
};
REX_STATIC_ASSERT_SIZE(D3DLockedRect, 0x08);

// XGOffsetResourceAddress adds the base to a header written with base 0. VB
// FetchLo is base | 3 and FetchHi is size | 0x10000002. IB FetchLo is base and
// FetchHi is size. Common bit 31 of an index buffer selects 32-bit indices,
// bits 30 to 29 are its endian swap mode.
struct D3DVertexBuffer {
  D3DResource resource;
  be_u32 FetchLo;
  be_u32 FetchHi;

  rex::xenos::VertexFetch Fetch() const {
    rex::xenos::VertexFetch fetch{};
    fetch.dword_0 = FetchLo;
    fetch.dword_1 = FetchHi;
    return fetch;
  }
  u32 BaseAddress(D3DResourceType type) const {
    return type == D3DResourceType::kIndexBuffer ? u32(FetchLo)
                                                 : u32(Fetch().address) * 4u;
  }
  u32 ByteSize(D3DResourceType type) const {
    return type == D3DResourceType::kIndexBuffer ? u32(FetchHi)
                                                 : u32(Fetch().size) * 4u;
  }
};
REX_STATIC_ASSERT_SIZE(D3DVertexBuffer, 0x20);
static_assert(offsetof(D3DVertexBuffer, FetchLo) == 0x18);
static_assert(offsetof(D3DVertexBuffer, FetchHi) == 0x1C);

struct D3DVertexShader {
  D3DResource resource;
};
struct D3DPixelShader {
  D3DResource resource;
};
struct D3DVertexDeclaration {
  D3DResource resource;
};
REX_STATIC_ASSERT_SIZE(D3DVertexShader, 0x18);
REX_STATIC_ASSERT_SIZE(D3DPixelShader, 0x18);
REX_STATIC_ASSERT_SIZE(D3DVertexDeclaration, 0x18);

// Layout as in thirdparty/XenosRecomp/XenosRecomp/shader.h.
struct ShaderContainer {
  be_u32 flags;
  be_u32 virtualSize;
  be_u32 physicalSize;
  be_u32 fieldC;
  be_u32 constantTableOffset;
  be_u32 definitionTableOffset;
  be_u32 shaderOffset;
  be_u32 field1C;
  be_u32 field20;
};
REX_STATIC_ASSERT_SIZE(ShaderContainer, 0x24);

// The offsets inside start past size, as in D3DXSHADER_CONSTANTTABLE.
struct ShaderConstantTable {
  be_u32 size;
  be_u32 headerSize;
  be_u32 creator;
  be_u32 version;
  be_u32 constants;
  be_u32 constantInfo;
  be_u32 flags;
  be_u32 target;
};
REX_STATIC_ASSERT_SIZE(ShaderConstantTable, 0x20);

struct ShaderConstantInfo {
  be_u32 name;
  be_u16 registerSet;
  be_u16 registerIndex;
  be_u16 registerCount;
  be_u16 reserved;
  be_u32 typeInfo;
  be_u32 defaultValue;
};
REX_STATIC_ASSERT_SIZE(ShaderConstantInfo, 0x14);

// Direct3D_CreateDevice allocates the public 0x2A00-byte D3DDevice plus private
// slots past it.
constexpr u32 kD3DDeviceAllocSize = 0x5000;

// Fetch constant N's pending bit in D3DDevice::m_Mask[2] is bit 43 - N.
constexpr u32 kFetchPendingSlot0Bit = 43;

struct D3DDevice {
  // [0] and [1] hold the pending VS and PS float constant groups, group g =
  // register / 4 at bit 63 - g. [2] holds the render state and fetch constant
  // bits, [3] the int and bool constant bits.
  be_u64 m_Mask[5];
  be_u32 m_pRing;
  be_u32 m_pRingLimit;
  be_u32 m_pRingGuarantee;
  be_u32 m_ReferenceCount;
  be_u32 m_SetRenderStateCall[97];
  be_u32 m_SetSamplerStateCall[20];
  be_u32 m_GetRenderStateCall[97];
  be_u32 m_GetSamplerStateCall[20];
  u8 pad_03E0[0x400 - 0x3E0];
  // 32 slots shared by texture and vertex fetch constants.
  TextureFetchConstant fetchConstants[32];
  be_f32 vsFloatConstants[256][4];
  be_f32 psFloatConstants[256][4];
  be_u32 vsBoolConstants[4];
  be_u32 psBoolConstants[4];
  u8 pad_2720[0x27A0 - 0x2720]; // int and loop constants
  be_f32 m_ClipPlanes[6][4];
  u8 pad_2800[0x28B8 - 0x2800];
  be_u32 rbBlendControl0;
  u8 pad_28BC[0x28D8 - 0x28BC];
  be_u32 rbBlendControl1;
  be_u32 rbBlendControl2;
  be_u32 rbBlendControl3;
  u8 pad_28E4[0x2A39 - 0x28E4];
  // D3DDevice_Reset sets bit 0x10.
  u8 resolutionApplied;
  u8 pad_2A3A[0x2D10 - 0x2A3A];
  be_u32 vertexDeclaration;
  u8 pad_2D14[0x2D3C - 0x2D14];
  // Bit 31 is the alpha blend enable, not a field of the Xenos register.
  be_u32 rbColorControl;
  u8 pad_2D40[0x2F88 - 0x2D40];
  // The recompiled D3DDevice_GetRenderTarget and
  // D3DDevice_GetDepthStencilSurface read these, so the hooks of the setters
  // have to write them.
  be_u32 renderTargetShadow[4];
  be_u32 depthStencilShadow;
  u8 pad_2F9C[0x3058 - 0x2F9C];
  D3DViewport9 viewport;
  D3DRect scissorRect;
  be_u32 pixelShader;
  be_u32 vertexShader;
  u8 pad_3088[0x3370 - 0x3088];
  u8 presentParams[124];
  u8 pad_33EC[0x4D38 - 0x33EC];
  be_u32 indexBuffer;
  u8 pad_4D3C[0x4DFC - 0x4D3C];
  be_u32 resolutionWidth;
  be_u32 resolutionHeight;
  be_u32 resolutionWidthDup;
  be_u32 resolutionConfig;
  u8 pad_4E0C[0x5000 - 0x4E0C];
};
REX_STATIC_ASSERT_SIZE(D3DDevice, 0x5000);
static_assert(offsetof(D3DDevice, m_pRing) == 0x028);
static_assert(offsetof(D3DDevice, m_SetRenderStateCall) == 0x038);
static_assert(offsetof(D3DDevice, m_SetSamplerStateCall) == 0x1BC);
static_assert(offsetof(D3DDevice, m_GetRenderStateCall) == 0x20C);
static_assert(offsetof(D3DDevice, m_GetSamplerStateCall) == 0x390);
static_assert(offsetof(D3DDevice, fetchConstants) == 0x400);
static_assert(offsetof(D3DDevice, vsFloatConstants) == 0x700);
static_assert(offsetof(D3DDevice, psFloatConstants) == 0x1700);
static_assert(offsetof(D3DDevice, vsBoolConstants) == 0x2700);
static_assert(offsetof(D3DDevice, psBoolConstants) == 0x2710);
static_assert(offsetof(D3DDevice, m_ClipPlanes) == 0x27A0);
static_assert(offsetof(D3DDevice, vertexDeclaration) == 0x2D10);
static_assert(offsetof(D3DDevice, rbColorControl) == 0x2D3C);
static_assert(offsetof(D3DDevice, renderTargetShadow) == 0x2F88);
static_assert(offsetof(D3DDevice, depthStencilShadow) == 0x2F98);
static_assert(offsetof(D3DDevice, viewport) == 0x3058);
static_assert(offsetof(D3DDevice, scissorRect) == 0x3070);
static_assert(offsetof(D3DDevice, pixelShader) == 0x3080);
static_assert(offsetof(D3DDevice, vertexShader) == 0x3084);
static_assert(offsetof(D3DDevice, indexBuffer) == 0x4D38);
static_assert(offsetof(D3DDevice, resolutionApplied) == 0x2A39);
static_assert(offsetof(D3DDevice, presentParams) == 0x3370);
static_assert(offsetof(D3DDevice, resolutionWidth) == 0x4DFC);
static_assert(offsetof(D3DDevice, rbBlendControl0) == 0x28B8);
static_assert(offsetof(D3DDevice, rbBlendControl1) == 0x28D8);
static_assert(offsetof(D3DDevice, rbBlendControl2) == 0x28DC);
static_assert(offsetof(D3DDevice, rbBlendControl3) == 0x28E0);

// BD's g_renderStateCache, written by bdSetRenderState.
struct BdRenderStateCache {
  u8 pad_0000[40];
  be_u32 zEnable;
  be_u32 zFunc;
  be_u32 zWriteEnable;
  be_u32 fillMode;
  be_u32 cullMode;
  u8 pad_003C[48];
  be_u32 stencilEnable;
  be_u32 twoSidedStencilMode;
  be_u32 stencilFail;
  be_u32 stencilZFail;
  be_u32 stencilPass;
  be_u32 stencilFunc;
  be_u32 stencilRef;
  // 0 means never written and stands for the runtime default 0xFFFFFFFF.
  be_u32 stencilMask;
  be_u32 stencilWriteMask;
  u8 pad_0090[212 - 144];
  be_u32 colorWriteEnable;
};
static_assert(offsetof(BdRenderStateCache, zEnable) == 0x28);
static_assert(offsetof(BdRenderStateCache, zFunc) == 0x2C);
static_assert(offsetof(BdRenderStateCache, zWriteEnable) == 0x30);
static_assert(offsetof(BdRenderStateCache, fillMode) == 0x34);
static_assert(offsetof(BdRenderStateCache, cullMode) == 0x38);
static_assert(offsetof(BdRenderStateCache, stencilEnable) == 0x6C);
static_assert(offsetof(BdRenderStateCache, twoSidedStencilMode) == 0x70);
static_assert(offsetof(BdRenderStateCache, stencilFail) == 0x74);
static_assert(offsetof(BdRenderStateCache, stencilZFail) == 0x78);
static_assert(offsetof(BdRenderStateCache, stencilPass) == 0x7C);
static_assert(offsetof(BdRenderStateCache, stencilFunc) == 0x80);
static_assert(offsetof(BdRenderStateCache, stencilRef) == 0x84);
static_assert(offsetof(BdRenderStateCache, stencilMask) == 0x88);
static_assert(offsetof(BdRenderStateCache, stencilWriteMask) == 0x8C);
static_assert(offsetof(BdRenderStateCache, colorWriteEnable) == 0xD4);
constexpr u32 kRsColorWriteEnable = 0xD4;

namespace addr {
constexpr u32 kRenderStateCache = 0x82DBE1A8;
constexpr u32 kRenderStateTable = 0x82751D68;
constexpr u32 kSamplerStateTable = 0x827521F8;
REX_GUEST_GLOBAL(be_u32, kCurrentRenderPassId, 0x82777474);
} // namespace addr

constexpr u64 kBDBlurPSHash = 0xD94E164866C3B9BCull;
constexpr u64 kBDFurPSHash = 0xD94FD5175EEE4951ull;

// bd_pe_ps_ms_weight: c0 to c12 are tap UV offsets, c26.x is the tap count.
constexpr u64 kMsWeightPSHash = 0x1E2676BD7DBBE4F7ull;
constexpr u32 kMsWeightOffsetReg = 0;
constexpr u32 kMsWeightMaxTaps = 13;
constexpr u32 kMsWeightCountReg = 26;

constexpr u32 kClearTarget = 0x1u;
constexpr u32 kClearZBuffer = 0x10u;
constexpr u32 kClearStencil = 0x20u;
constexpr u32 kClearAll = kClearTarget | kClearZBuffer | kClearStencil;

constexpr u32 kResolveDepthStencil = 0x4u;
constexpr u32 kResolveExponentBiasShift = 26;

inline void InitResourceHeader(D3DResource &r, D3DResourceType type) {
  r.Common = u32(type);
  r.ReferenceCount = 1u;
  r.Fence = 0u;
  r.ReadFence = 0u;
  r.Identifier = 0u;
  r.BaseFlush = 0u;
}

} // namespace bd::gpu
