/**
 * @file    gpu/resources.h
 * @brief   The records the renderer keeps for each guest D3D9 resource:
 *          textures, buffers, shaders, vertex declarations.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 *
 * Each struct opens with the X360 header layout the recompiled engine reads
 * (see gpu/d3d.h) and continues with the plume objects backing it.
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <rex/types.h>
#include <rex/utility.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <plume_render_interface.h>

#include "gpu/d3d.h"
#include "gpu/shaders/shader_cache.h"

namespace bd::gpu {

enum class ResourceType : u32 {
  Texture = 0,
  VolumeTexture = 1,
  VertexBuffer = 2,
  IndexBuffer = 3,
  RenderTarget = 4,
  DepthStencil = 5,
  VertexDeclaration = 6,
  VertexShader = 7,
  PixelShader = 8,
};

union GuestTextureX360 {
  D3DTexture as_texture;
  D3DSurface as_surface;
  u8 raw[52];
};
REX_STATIC_ASSERT_SIZE(GuestTextureX360, 0x34);

struct GuestTexture : rex::NonCopyable {
  GuestTextureX360 x360;

  ResourceType type = ResourceType::Texture;
  u32 selfVa = 0;

  std::unique_ptr<plume::RenderTexture> textureHolder;
  // Written only through SetTexture.
  plume::RenderTexture *texture = nullptr;
  std::unique_ptr<plume::RenderTextureView> textureView;
  // width and height are what the engine asked for and what it reads back
  // through the GetDesc calls. The host resource is hostWidth by hostHeight,
  // the logical size times the per-axis scale.
  u32 width = 0;
  u32 height = 0;
  // Written only through SetScale.
  float scaleX = 1.0f;
  float scaleY = 1.0f;
  u32 hostWidth = 0;
  u32 hostHeight = 0;
  u32 depth = 0;
  u32 mipLevels = 1;
  plume::RenderFormat format = plume::RenderFormat::UNKNOWN;
  u32 guestFormat = 0;
  // Written only through SetDescriptorIndex.
  u32 descriptorIndex = ~u32{0};
  // Written only through SetLayout.
  plume::RenderTextureLayout layout = plume::RenderTextureLayout::UNKNOWN;
  // Written only through SetViewDimension.
  plume::RenderTextureViewDimension viewDimension =
      plume::RenderTextureViewDimension::UNKNOWN;
  // Written only through SetSampleCount.
  plume::RenderSampleCounts sampleCount = plume::RenderSampleCount::COUNT_1;
  // Written only through SetSourceSurface.
  GuestTexture *sourceSurface = nullptr;
  std::unordered_set<GuestTexture *> destinationTextures;
  float resolveExpScale = 1.0f;
  u32 resolveLevel = 0;
  u32 resolveFace = 0;
  bool registered = false;
  bool pendingDestroy = false;
  bool pendingGPURead = false;
  bool reflection = false;
  // Set by the shadow creation sites, which have a size setting of their own.
  bool scaleExempt = false;
  // The SurfaceRegistry pool a surface was created in, 0 for the shared one.
  u8 surfacePool = 0;
  // Any CPU write marks content that a recreate at another size would lose.
  bool cpuWritten = false;
  // The first GPU write decides once whether this texture takes the host scale.
  bool scaleDecided = false;
  bool roleNamed = false;
  bool framebufferAttached = false;
  std::unordered_map<const plume::RenderTexture *,
                     std::unique_ptr<plume::RenderFramebuffer>>
      framebuffers;
  u32 mappedMemory = 0;
  // Written only through SetCompanion2D and SetCompanionCube.
  std::unique_ptr<GuestTexture> companion2D;
  std::unique_ptr<GuestTexture> companionCube;

  static u32 HostExtent(u32 logical, float scale) {
    return logical ? std::max(1u, static_cast<u32>(std::lround(
                                      static_cast<float>(logical) * scale)))
                   : 0u;
  }
  void SetSize(u32 w, u32 h) {
    width = w;
    height = h;
    hostWidth = HostExtent(w, scaleX);
    hostHeight = HostExtent(h, scaleY);
  }

  // Steps on every change to any texture's host resource, layout, resolve
  // link, descriptor, view dimension, sample count, scale or companions, on
  // every texture destroyed and on every texture slot bind. The draw path
  // skips its sampled texture transitions while the value is unchanged.
  static u64 StateGeneration() {
    return stateGeneration.load(std::memory_order_relaxed);
  }
  static void MarkStateChanged() {
    stateGeneration.fetch_add(1, std::memory_order_relaxed);
  }
  // Steps with StateGeneration on every change except a layout change and a
  // slot bind. The shared constants reuse their per-slot results while the
  // value is unchanged.
  static u64 SampleGeneration() {
    return sampleGeneration.load(std::memory_order_relaxed);
  }
  static void MarkSampleChanged() {
    sampleGeneration.fetch_add(1, std::memory_order_relaxed);
    MarkStateChanged();
  }
  void SetTexture(plume::RenderTexture *t) {
    texture = t;
    MarkSampleChanged();
  }
  void SetLayout(plume::RenderTextureLayout l) {
    layout = l;
    MarkStateChanged();
  }
  void SetSourceSurface(GuestTexture *src) {
    sourceSurface = src;
    MarkSampleChanged();
  }
  void SetDescriptorIndex(u32 index) {
    descriptorIndex = index;
    MarkSampleChanged();
  }
  void SetViewDimension(plume::RenderTextureViewDimension d) {
    viewDimension = d;
    MarkSampleChanged();
  }
  void SetSampleCount(plume::RenderSampleCounts c) {
    sampleCount = c;
    MarkSampleChanged();
  }
  // Leaves hostWidth and hostHeight as they are. Callers follow with SetSize
  // or RecreateTexture.
  void SetScale(float x, float y) {
    scaleX = x;
    scaleY = y;
    MarkSampleChanged();
  }
  void SetCompanion2D(std::unique_ptr<GuestTexture> t) {
    companion2D = std::move(t);
    MarkSampleChanged();
  }
  void SetCompanionCube(std::unique_ptr<GuestTexture> t) {
    companionCube = std::move(t);
    MarkSampleChanged();
  }

  GuestTexture() = default;
  explicit GuestTexture(ResourceType t) : type(t) {}
  ~GuestTexture() { MarkSampleChanged(); }

private:
  static inline std::atomic<u64> stateGeneration{0};
  static inline std::atomic<u64> sampleGeneration{0};
};

union GuestBufferX360 {
  D3DVertexBuffer as_vertex_buffer; // 32 bytes
  D3DIndexBuffer as_index_buffer;   // 32 bytes
  u8 raw[32];
};
REX_STATIC_ASSERT_SIZE(GuestBufferX360, 0x20);

struct GuestBuffer : rex::NonCopyable {
  GuestBufferX360 x360;

  ResourceType type = ResourceType::VertexBuffer;
  u32 selfVa = 0;

  std::unique_ptr<plume::RenderBuffer> buffer;
  // Block mode: a physical mesh can be a non-owning offset view into a shared
  // per-block RenderBuffer (owned by physical_buffers' block map). Then
  // draw/lock bind blockBuffer at blockOffset, 'buffer' stays null, and the
  // block owns the lifetime. Host buffers leave blockBuffer null and own
  // 'buffer'.
  plume::RenderBuffer *blockBuffer = nullptr;
  u32 blockOffset = 0;
  // Guest memory scratch the engine Locks into. Host VB/IB: a reblue
  // System heap block owned here (ownsMirror), freed on destroy. Physical
  // buffers: aliases the engine's own base address (!ownsMirror).
  u32 guestMirrorVa = 0;
  bool ownsMirror = false;
  u32 dataSize = 0;
  plume::RenderFormat format = plume::RenderFormat::UNKNOWN;
  u32 guestFormat = 0;

  // True once a host RenderBuffer (owned or block-shared) backs this buffer.
  bool hasBuffer() const { return blockBuffer != nullptr || buffer != nullptr; }
  // 'offset' bytes in, past the block view's base. Caller checks hasBuffer().
  plume::RenderBufferReference bufferRef(u32 offset) const {
    return (blockBuffer ? blockBuffer : buffer.get())->at(blockOffset + offset);
  }

  GuestBuffer() = default;
  explicit GuestBuffer(ResourceType t) : type(t) {}
};

// VertexShader / PixelShader, both bare D3DResource (24 bytes).
struct GuestShader : rex::NonCopyable {
  D3DVertexShader x360; // == D3DPixelShader layout

  ResourceType type = ResourceType::VertexShader;
  u32 selfVa = 0;

  std::unique_ptr<plume::RenderShader> shader;
  const ShaderCacheEntry *shaderCacheEntry = nullptr;
  // Spec constant shaders link a distinct RenderShader per masked
  // g_SpecConstants() value. 'shader' above is the mask-0 / hcg-HLSL variant.
  std::unordered_map<u32, std::unique_ptr<plume::RenderShader>> linkedShaders;

  GuestShader() = default;
  explicit GuestShader(ResourceType t) : type(t) {}
};

u64 ShaderHash(const GuestShader *s);

struct GuestVertexElement {
  be_u16 stream;
  be_u16 offset;
  be_u32 type;
  u8 method;
  u8 usage;
  u8 usageIndex;
  u8 padding;
};
REX_STATIC_ASSERT_SIZE(GuestVertexElement, 0x0C);

struct GuestVertexDeclaration : rex::NonCopyable {
  D3DVertexDeclaration x360;

  ResourceType type = ResourceType::VertexDeclaration;
  u32 selfVa = 0;

  u64 hash = 0;
  std::unique_ptr<plume::RenderInputElement[]> inputElements;
  std::unique_ptr<GuestVertexElement[]> vertexElements;
  u32 inputElementCount = 0;
  u32 vertexElementCount = 0;
  // Per-semantic-index bitmask: bit N = the element with semantic index N uses
  // a 16-bit packed format (SHORT2/4, *_N, USHORT2/4N, FLOAT16_2/4) and needs
  // the shader-side .yxwz swap (swapFloats()) to undo the engine's bswap32 of
  // physical VBs. Pushed into g_SwappedXxx shared constants.
  u32 swappedTexcoords = 0;
  u32 swappedNormals = 0;
  u32 swappedBinormals = 0;
  u32 swappedTangents = 0;
  u32 swappedBlendWeights = 0;
  u32 swappedPositions = 0;
  // Per-TEXCOORD bit for SHORT2/SHORT4 (non-normalized) elements on D3D12.
  // Those IA slots bind R16G16(B16A16)_UINT so sintTexcoord() sign-extends
  // and casts back to the X360 raw-int-as-float vfetch the shader math (e.g.
  // (uv+1)/512) expects. SHORT2N/4N stay SNORM and leave the bit clear.
  u32 sintTexcoords = 0;
  bool hasR11G11B10Normal = false;
  bool vertexStreams[16]{};
  u32 indexVertexStream = 0;

  GuestVertexDeclaration() = default;
};

// Reserved bindless descriptors for unbound textures: a shader may legally
// index these for dimensions it does not use.
enum : u32 {
  kNullTexture2DDescriptorIndex = 0,
  kNullTexture3DDescriptorIndex = 1,
  kNullTextureCubeDescriptorIndex = 2,
  kNullTextureDescriptorCount = 3,
};

// Sentinel for "not registered with the bindless heap yet".
constexpr u32 kInvalidDescriptorIndex = ~u32{0};

// 256-aligned (PITCH_ALIGNMENT 0x100) row pitch in bytes for one mip-0 row of
// 'tex'. Drives the LockRect scratch size and the copyTextureRegion footprint.
u32 ComputeTexturePitch(const GuestTexture *tex);

GuestShader *CreateShader(const be_u32 *function, ResourceType type);

// Mask-0 cache / hcg-HLSL shaders return GuestShader::shader directly, and
// spec constant ones are DXC-linked per masked value into linkedShaders.
// nullptr on failure.
plume::RenderShader *GetOrLinkShader(GuestShader *shader, u32 specConstants);

// By microcode hash (== ShaderCacheEntry::hash). nullptr if not yet created.
GuestShader *FindGuestShaderByHash(u64 hash);

// Unlinks every cache entry from the shader a title load created for it.
void ResetShaderCacheEntries();

// 4x4 neutral-white, process lifetime. SetTexture substitutes it for content
// textures reblue cannot resolve.
GuestTexture *GetOrCreateDebugTexture();

} // namespace bd::gpu
